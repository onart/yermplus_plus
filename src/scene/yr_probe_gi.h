#ifndef YR_PROBE_GI_H_
#define YR_PROBE_GI_H_

// 프로브 GI(spec-09b RT3, spec-09 §7·§8): 보기 둘레 이산 프로브의 irradiance 를 시분할·히스테리시스로 유지하고, 화면은 프로브를 보간해
// 간접 확산광으로 씁니다(직접광·그림자는 기존 경로). 표면 프로브(화면 타일마다 하나) + 부피 프로브(월드 고정 계단 클립맵)를 섞습니다.
// RT3a 는 바탕(자원·읽는 계약·배치 입력 계약·테두리)이고, 배치·추적·섞기 계산은 RT3b·c 입니다.
//
//   노드    ProbeGI 는 컴퓨트 노드입니다(ComputeGraph). 보기 하나(View3D::setProbeGI)의 주 패스 노드 앞에 윗단이 선행으로 겁니다.
//           그래프: 깊이 선행 노드(깊이 sampledAfter + 얇은 법선 타깃) → ProbeGI → 주 forward 노드(깊이는 타깃 공유 shareFrom + LOAD,
//           spec-04q G9b) — deferred 는 G 버퍼 사슬 → ProbeGI → 사슬 안 가산 패스(ProbeIndirectLighting). 연결은 윗단이 합니다.
//   입력    배치 입력 계약 ProbeGIInput: 깊이 텍스처(역 Z, 저장 깊이) + 법선 텍스처 + 부호화(ProbeNormalEncoding). 크기가 같아야 하고
//           타일 격자는 이 크기와 타일 크기(ProbeGIBudget::tileSize)로 정해집니다(열 = 올림(너비 / 타일)). 텍셀 좌표는 그 타깃의 텍셀
//           (= 그 패스 조각 셰이더의 gl_FragCoord.xy)입니다. 어느 길(forward 의 얇은 법선 / deferred 의 G 버퍼 법선)로 줄지는 윗단이 고릅니다.
//   자원    표면  타일마다 프로브 기록(probeRecords, 저장 버퍼, YrProbeRecord = 월드 위치·무효면 w < 0 + 법선 — probe_layout.glsl).
//                 irradiance 아틀라스(surfaceIrradiance, RGBA16F 저장 2D): 프로브 i 는 칸 (i mod 열, i / 열), 칸마다 (N + 2)² 텍셀에
//                 팔면체 N×N(gbuffer.glsl 꼴, 아래 반구 접음) + 테두리 1 텍셀. 테두리는 ProbeGI 의 실행이 매 프레임 안쪽에서 붙입니다
//                 (DDGI 꼴: 변은 맞은편을 뒤집어, 모서리는 대각 모서리).
//           부피  계단 클립맵(clipmapSH(i), RGBA16F 저장 3D 칸 수³, i = 계단 × 3 + 채널(R·G·B)). 칸의 값은 (a0, a1) 이고
//                 irradiance = max(0, a0 + dot(a1, n)) 입니다(SH L1 을 irradiance 로 접은 꼴). 칸 i 는 월드 (i + 0.5) × 칸 크기의 값이고
//                 텍스처 자리는 i mod 칸 수(고리 주소 — 계단이 칸 단위로 옮겨도 다시 표본하지 않음). 계단 l 의 칸 크기 = 첫 칸 × 2^l,
//                 가운데 = 카메라 위치를 칸 크기의 배수로 내린 점(clipmapCenter).
//   읽는 계약 세트 1 프로브 판(View3D::probeViewSet, probe_layout.glsl·probe_sample.glsl): 정적 UBO(ProbeParams) + 보기 UBO + 기록 +
//           그림자 아틀라스 + irradiance 아틀라스 + 클립맵[계단 4 × 3] + 비교·선형 샘플러. 섞기는 probe_sample.glsl 머리.
//   접근자  probeRecords·surfaceIrradiance·clipmapSH 는 읽기 전용 핸들입니다. 내용은 위 형식이고 엔진 실행(RT3b·c 의 배치·추적)이
//           씁니다. 윗단(사용자 추적기·디버그·합성 시험)이 자기 컴퓨트 노드로 써도 되고, 그 노드를 이 노드의 선행으로 겁니다.
//           자원은 크기·옵션이 바뀌면 새로 만들므로(핸들이 바뀜) 쓸 때마다 다시 읽습니다.
//   손잡이  ProbeGIOptions 는 자원을 만들 때(방향 N·클립맵 칸 수·계단 수·첫 칸 크기), ProbeGIBudget 은 프레임마다입니다(규칙 15 —
//           예산은 윗단). 엔진은 변화를 스스로 감지해 예산을 바꾸지 않습니다.
//   백엔드  컴퓨트·저장 3D(GfxFeature::STORAGE_TEXTURE_3D)가 있어야 합니다. 없으면 create 가 실패합니다. 추적(RT3b)은 RAY_QUERY.
//   스레드  tick 스레드 전용(record 는 기록 콜백).

#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"
#include "../math/yr_math.h"

#include <cstdint>

namespace yr {
    class View3D;

    /// 배치 입력의 법선 부호화(머리말 "입력").
    enum class ProbeNormalEncoding : uint8_t {
        /// 얇은 법선 타깃: RG 에 팔면체 [-1, 1]²(gbuffer.glsl 꼴, 아래 반구 접음) — LitPipeline::depthNormalPrepass 가 RG16_FLOAT 에 씀.
        OCTAHEDRAL,
        /// deferred G 버퍼 첨부 2(RGBA8_UNORM, 팔면체 12 + 12 비트 — gbuffer.glsl yrGBufferEncodeNormal).
        GBUFFER,
    };

    /// 배치 입력 계약(머리말 "입력").
    struct ProbeGIInput {
        /// 깊이(역 Z, 저장 깊이 0~1, 먼 면 0). 패스 깊이 타깃의 sampledAfter 텍스처(MSAA 면 resolve 결과).
        Texture depth;
        /// 법선. depth 와 같은 크기.
        Texture normal;
        ProbeNormalEncoding encoding = ProbeNormalEncoding::OCTAHEDRAL;
    };

    /// 자원을 만들 때 정하는 것(머리말 "손잡이", spec-09b Q6).
    struct ProbeGIOptions {
        /// 팔면체 방향 변 N(6 → 36 방향, 8 → 64 방향). 2 이상 16 이하.
        uint32_t directions = 8;
        /// 클립맵 계단 한 변의 칸 수(4 이상 64 이하, 짝수).
        uint32_t clipmapCells = 32;
        /// 클립맵 계단 수(1~4).
        uint32_t clipmapLevels = 4;
        /// 첫 계단의 칸 크기(월드 단위, > 0). 계단마다 2 배.
        float clipmapFirstCell = 0.5f;
    };

    /// 프레임마다의 손잡이(머리말 "손잡이", spec-09b Q5·Q6·Q8). RT3a 는 타일·섞기 손잡이만 씁니다(나머지는 RT3b·c).
    struct ProbeGIBudget {
        /// 표면 타일 픽셀 크기(1 이상). 바꾸면 표면 자원을 새로 만듭니다.
        uint32_t tileSize = 16;
        /// 표면 섞기: 가중치 합 문턱(> 0). 아래면 모자란 만큼 부피 값(probe_sample.glsl).
        float blendThreshold = 0.5f;
        /// 표면 섞기: 깊이 문턱(평면 거리 / 카메라 거리, > 0).
        float depthThreshold = 0.05f;
        /// 표면 섞기: 법선 가중 지수(≥ 0).
        float normalPower = 4.0f;
    };

    /// 프로브 GI 노드(머리말). 복사·이동하지 않습니다.
    class ProbeGI final : public ComputeGraph, ComputeRecorder {
    public:
        ProbeGI();
        /// 보기에서 떼어냅니다(View3D::setProbeGI(nullptr) 와 같음).
        ~ProbeGI() override;
        ProbeGI(const ProbeGI&) = delete;
        ProbeGI& operator=(const ProbeGI&) = delete;

        /// 클립맵 자원과 셰이더를 만듭니다. 다시 부르면 옵션이 다를 때만 새로 만듭니다(핸들이 바뀜). 옵션이 범위 밖이면 알린 뒤 false,
        /// 컴퓨트·저장 3D 가 없으면(UNSUPPORTED, Graphics::lastReason) false(조용히 — 지원 질의가 거짓인 것은 잘못이 아님).
        bool create(const ProbeGIOptions& options = ProbeGIOptions{});
        bool isCreated() const noexcept { return static_cast<bool>(borderPipeline); }
        const ProbeGIOptions& getOptions() const noexcept { return options; }

        /// 배치 입력(머리말 "입력"). 표면 자원을 바로 맞춥니다(create 뒤라면 — 접근자 핸들이 이때 생기거나 바뀜). 빈 깊이·법선이면
        /// 표면 자원을 놓습니다. 크기가 다르면 알린 뒤 false(그대로 둠).
        bool setInput(const ProbeGIInput& input);
        const ProbeGIInput& getInput() const noexcept { return input; }
        /// 손잡이. 범위 밖이면 알린 뒤 false(그대로 둠). 타일 크기가 바뀌면 표면 자원을 바로 새로 만듭니다(핸들이 바뀜).
        bool setBudget(const ProbeGIBudget& budget);
        const ProbeGIBudget& getBudget() const noexcept { return budget; }

        /// 타일 격자의 열·행(입력이 없으면 0).
        uint32_t tileColumns() const noexcept { return columns; }
        uint32_t tileRows() const noexcept { return rows; }
        /// 계단 level 의 가운데(마지막 실행 때). 계단 밖이면 (0, 0, 0).
        vec3 clipmapCenter(uint32_t level) const;

        /// 읽기 전용 접근자(머리말 "접근자"). 없으면 빈 핸들.
        const StorageBuffer& probeRecords() const noexcept { return records; }
        const Texture& surfaceIrradiance() const noexcept { return irradiance; }
        /// i = 계단 × 3 + 채널(0 R, 1 G, 2 B). 범위 밖은 알린 뒤 빈 핸들.
        const Texture& clipmapSH(uint32_t i) const;

        /// 세트 1 프로브 판의 ProbeParams(정적 UBO, 프레임마다 다시 씀)와 테두리를 붙인 읽는 쪽 아틀라스. View3D 가 묶습니다.
        const UniformBuffer& paramsBuffer() const noexcept { return params; }
        const Texture& readAtlas() const noexcept { return atlas; }

    private:
        friend class View3D;
        /// 표면 자원(격자 크기)을 입력·타일에 맞춥니다.
        bool fitSurface();
        void record(ComputePass& pass) override;
        /// 보기 갱신(View3D, tick)이 부름: 표면 자원을 맞추고 ProbeParams 를 씁니다(카메라 camera 로 클립맵 가운데).
        void update(const vec3& camera);

        ProbeGIOptions options;
        ProbeGIBudget budget;
        ProbeGIInput input;
        uint32_t columns = 0, rows = 0, fittedTile = 0, fittedWidth = 0, fittedHeight = 0;
        StorageBuffer records;
        Texture irradiance;      // 생산자가 쓰는 안쪽(접근자)
        Texture atlas;           // 테두리를 붙인 읽는 쪽(세트 1 프로브 판)
        Texture clipmap[12];
        UniformBuffer params;
        Sampler pointSampler;    // 테두리 패스의 texelFetch 짝
        Sampler linearSampler;   // 세트 1 프로브 판의 프로브 선형(REPEAT)
        ShaderModule borderShader;
        ComputePipeline borderPipeline;
        ShaderResourceSet borderSet;
        vec3 centers[4];
        View3D* view = nullptr;
    };
}

#endif // YR_PROBE_GI_H_
