#ifndef YR_RAY_SHADOW_MASK_H_
#define YR_RAY_SHADOW_MASK_H_

// 광선 그림자 마스크(spec-09d RTD): 직접광의 가시성을 그림자 맵 대신 광선으로 구해 빛마다 1 비트로 굽고, 조명 셰이더가 그것을 읽습니다
// (LitShadowMode::RAY_MASK — 조명 셰이더는 광선을 쏘지 않음). 딱딱한 그림자(축 1 (가)), 셰이딩 식은 그대로입니다.
//
//   노드    RayShadowMask 는 컴퓨트 노드입니다(ComputeGraph). 보기 하나(View3D::setRayShadowMask)의 주 패스 노드 앞에 윗단이 선행으로 겁니다.
//           그래프: 깊이·법선 선행 노드(깊이 sampledAfter + 얇은 법선 타깃, LitPipeline::depthNormalPrepass) → RayShadowMask → 주 forward 노드
//           (깊이는 타깃 공유 shareFrom + LOAD). 빌더(SceneAccelBuilder)도 이 노드의 선행입니다(보기는 선행 노드의 선행이라 먼저 돎). 연결은 윗단이 합니다.
//           deferred(spec-09d RTD-b)는 G 버퍼 패스 → RayShadowMask → 조명 패스(yr_lit.h 머리말 "마스크 판"), 프로브 GI 와 함께면 깊이·법선
//           선행 하나를 이 노드와 ProbeGI 가 함께 읽습니다(둘 다 주 패스의 선행).
//   입력    RayShadowMaskInput: 깊이 텍스처(역 Z, 저장 깊이) + 법선 텍스처 + 부호화(ProbeNormalEncoding — 프로브 GI 와 같은 배치 입력 계약,
//           yr_probe_gi.h 머리말 "입력" — deferred 는 G 버퍼 깊이 + 첨부 2, GBUFFER). 크기가 같아야 하고 텍셀 좌표는 그 타깃의 텍셀(= 조명 패스 조각 셰이더의 gl_FragCoord.xy)입니다.
//           조명 패스는 입력과 같은 크기여야 합니다(감지하지 않음).
//   해상도  RayShadowMaskResolution: FULL(배율 1)·HALF(2)·QUARTER(4). 마스크 크기 = 올림(입력 / 배율). 텍셀 t 의 대표 픽셀 =
//           t × 배율 + 배율 / 2(입력 안으로 자름)이고 광선은 그 픽셀에서만 쏩니다. FULL 도 같은 컴퓨트 패스로 굽습니다(spec-09d 축 3).
//   빛      보기의 세트 1 칸(노드 빌더의 씬, 첫 조합 — 프로브 GI 와 같음)의 빛 블록을 빛 번호(블록 번호) 순서로 돕니다. 광선 그림자 표시
//           (SceneLightBase::setRayShadow)가 없는 빛은 광선을 쏘지 않고 비트 1 입니다. 엔진이 빛 수를 자르지 않습니다(비용은 빛 수에 비례).
//           보기가 빛 클러스터를 켜고 그 칸에 클러스터가 있으면(View3D::setLightClustersEnabled, spec-09d RTD-b) 클러스터 판
//           (ray_shadow_mask_cluster.comp)으로 돌아 블록 앞 방향광 D 개 뒤 텍셀 대표 점의 클러스터 목록만 돕니다. 빛 번호 = D + 클러스터 빛 배열
//           번호(블록 번호와 같은 꼴이고 32 개를 넘으면 둘째 구획부터), 목록에 없는 빛은 그 점에 닿지 않아 비트 1 입니다.
//   실행    ray_shadow_mask.comp(머리 참고): 대표 픽셀 → 월드 점·법선 → 빛마다 미리 거름 → 광선 하나(TLAS, 인스턴스 마스크
//           SCENE_RAY_MASK_OPAQUE, 첫 맞음) → 비트. 안내 텍스처에 대표 픽셀의 뷰 깊이·법선을 씁니다. 빌더에 TLAS 가 없거나 입력이 없거나
//           보기가 이 노드의 씬을 보지 않으면 돌지 않고, 보기는 마스크 판을 만들지 않습니다(그 판의 항목을 그리지 않음).
//   자원    마스크 단어(maskWords, 저장 버퍼 uint): 구획 = 빛 32 개, 단어 = words[구획 × (너비 × 높이) + y × 너비 + x], 빛 번호 b 는
//           구획 b / 32 의 비트 b % 32(1 = 빛이 닿음). 빛 수가 늘어 구획이 모자라면 새로 만듭니다(핸들이 바뀜, 줄이지 않음).
//           안내(guide, RGBA16_FLOAT 저장 2D, 마스크 크기): x = 뷰 공간 깊이(먼 면 0), yz = 법선 팔면체, w = 0.
//   읽는 계약 세트 1 마스크 판(View3D::rayShadowMaskViewSet, light_layout.glsl YR_RAY_MASK·visibility_raymask.glsl): 정적 UBO 마스크 값
//           (RayShadowMaskParams) + 보기 UBO + 마스크 단어 + 그림자 아틀라스 + 안내 + 비교·점 샘플러. 조명은 픽셀마다 깊이 인식 4탭
//           업샘플(visibility_raymask.glsl 머리)로 0~1 가시성을 만듭니다(FULL 은 자기 텍셀 하나).
//           반투명 면(반투명 종류)도 같은 마스크를 읽어 자기 자리가 아니라 뒤 불투명 면의 가시성을 받습니다(알려진 틀림 — 마스크는 깊이 선행의
//           불투명 면 기준. 반투명 받기는 반투명·색 그림자(spec-09d 축 6 나중 몫)와 함께 다룸, 사용자 2026-11-13).
//   백엔드  RAY_QUERY(Vulkan·D3D12)만. 없으면 create 가 UNSUPPORTED 로 실패합니다(조용히 — Graphics::lastReason, 고르기는 윗단이
//           supports(RAY_QUERY)로, 엔진 자동 폴백 없음).
//   세기    setRayCounting(true) 면 세기 판(ray_shadow_mask_count.comp·ray_shadow_mask_cluster_count.comp, 매크로 YR_RAY_MASK_COUNT)으로 돌아
//           쏜 광선 수(미리 거름을 지난 빛 × 텍셀)를 누적 카운터(rayCounter, uint 하나, 2³² 에서 돎)에 더합니다(spec-09d RTD-c 측정용, 기본 끔 —
//           끄면 보통 판 그대로). 카운터는 셰이더가 쓰는 버퍼라 CPU 가 지우지 않습니다: 두 번 읽어(Graphics::readback) 차를 냅니다.
//   스레드  tick 스레드 전용(record 는 기록 콜백).

#include "yr_probe_gi.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"

#include <cstdint>
#include "../core/yr_array.h"

namespace yr {
    class View3D;
    class SceneAccelBuilder;

    /// 배치 입력(머리말 "입력"). ProbeGIInput 과 같은 꼴입니다.
    struct RayShadowMaskInput {
        /// 깊이(역 Z, 저장 깊이 0~1, 먼 면 0). 패스 깊이 타깃의 sampledAfter 텍스처.
        Texture depth;
        /// 법선. depth 와 같은 크기.
        Texture normal;
        ProbeNormalEncoding encoding = ProbeNormalEncoding::OCTAHEDRAL;
    };

    /// 마스크 해상도(머리말 "해상도").
    enum class RayShadowMaskResolution : uint8_t {
        FULL,
        HALF,
        QUARTER,
    };

    /// 광선 그림자 마스크 노드(머리말). 복사·이동하지 않습니다.
    class RayShadowMask final : public ComputeGraph, ComputeRecorder {
    public:
        RayShadowMask();
        /// 보기에서 떼어냅니다(View3D::setRayShadowMask(nullptr) 와 같음).
        ~RayShadowMask() override;
        RayShadowMask(const RayShadowMask&) = delete;
        RayShadowMask& operator=(const RayShadowMask&) = delete;

        /// 셰이더·샘플러·값 버퍼를 만듭니다. 이미 만들었으면 true. RAY_QUERY 가 없으면 UNSUPPORTED(Graphics::lastReason)로 조용히 false.
        bool create();
        bool isCreated() const noexcept { return static_cast<bool>(pipeline); }

        /// 배치 입력(머리말 "입력"). 마스크 자원을 바로 맞춥니다(만든 뒤라면). 빈 깊이·법선이면 자원을 놓습니다. 크기가 다르거나 부호화가
        /// 열거형 밖이면 알린 뒤 false(그대로 둠).
        bool setInput(const RayShadowMaskInput& input);
        const RayShadowMaskInput& getInput() const noexcept { return input; }
        /// 해상도(머리말 "해상도"). 바뀌면 자원을 바로 새로 만듭니다(핸들이 바뀜). 열거형 밖은 알린 뒤 false. 기본 FULL.
        bool setResolution(RayShadowMaskResolution resolution);
        RayShadowMaskResolution getResolution() const noexcept { return resolution; }
        /// 장면(TLAS 와 빛·카메라를 읽을 씬). RAY_QUERY 가 없으면 알린 뒤 false(그대로 둠). nullptr 이면 돌지 않습니다. 빌더가 먼저 사라지면
        /// 그 전에 setAccel(nullptr) 을 부릅니다.
        bool setAccel(SceneAccelBuilder* builder);
        SceneAccelBuilder* getAccel() const noexcept { return accel; }

        /// 마스크 크기(입력이 없으면 0)와 구획 수(빛 32 개마다 하나, 지금 자원).
        uint32_t maskWidth() const noexcept { return width; }
        uint32_t maskHeight() const noexcept { return height; }
        uint32_t maskLayers() const noexcept { return layerCapacity; }
        /// 읽기 전용 접근자(머리말 "자원"). 없으면 빈 핸들. 자원을 새로 만들면 핸들이 바뀌므로 쓸 때마다 다시 읽습니다.
        const StorageBuffer& maskWords() const noexcept { return words; }
        const Texture& guide() const noexcept { return guideTexture; }
        /// 세트 1 마스크 판의 값(정적 UBO, 프레임마다 다시 씀). View3D 가 묶습니다.
        const UniformBuffer& paramsBuffer() const noexcept { return params; }

        /// 광선 세기(머리말 "세기"). 켤 때 처음이면 세기 판 셰이더·카운터를 만듭니다(실패하면 알린 뒤 false, 그대로 둠). create 전이면 false.
        bool setRayCounting(bool on);
        bool isRayCounting() const noexcept { return counting; }
        /// 누적 광선 카운터(머리말 "세기", uint 하나). 세기를 켠 적이 없으면 빈 핸들.
        const StorageBuffer& rayCounter() const noexcept { return counter; }

        /// 들고 있는 GPU 자원의 바이트 합(측정용): 마스크 단어·안내·값·표시 비트. 만들 때 준 크기로 셉니다.
        uint64_t memorySize() const;

    private:
        friend class View3D;
        /// 자원(마스크·안내)을 입력·해상도·구획 수에 맞춥니다.
        bool fit(uint32_t layers);
        /// 보기 갱신(View3D, tick)이 부름: 보기의 세트 1 버퍼(viewBuffer)와 칸(index)·빌더의 TLAS·빛 수·광선 그림자 표시 비트(bits, 빛 번호마다)를
        /// 받아 값·표시를 쓰고 세트(세트 1 = 마스크 컴퓨트 판)를 맞춥니다. 이번 실행이 돌면 true(보기는 그때만 마스크 판을 만듦). viewBuffer 가
        /// 빈 핸들이면 돌지 않습니다.
        /// clusterBuffer 가 빈 핸들이 아니면 클러스터 판(머리말 "빛", 보기의 클러스터 저장 버퍼 — 칸은 index)으로 돕니다.
        bool update(const UniformBuffer& viewBuffer, uint32_t index, uint32_t lightCount, const Array<uint32_t>& bits,
                    const StorageBuffer* clusterBuffer);
        void record(ComputePass& pass) override;

        RayShadowMaskInput input;
        RayShadowMaskResolution resolution = RayShadowMaskResolution::FULL;
        uint32_t width = 0, height = 0, scale = 1, layerCapacity = 0;
        StorageBuffer words;          // 마스크 단어
        Texture guideTexture;         // 안내
        UniformBuffer params;         // RayShadowMaskParams
        uint32_t paramsCopy[12]{};    // params 의 CPU 사본(보기의 프로브 마스크 판이 이어 씀)
        StorageBuffer castBits;       // 광선 그림자 표시 비트(갱신 가능)
        uint32_t castWords = 0;       // castBits 의 단어 수
        Sampler pointSampler;
        ShaderModule shader;
        ComputePipeline pipeline;
        ShaderModule clusterShader;   // 클러스터 판(머리말 "빛")
        ComputePipeline clusterPipeline;
        ShaderResourceSet sets[3];    // 세트 0(씀)·2(읽음)·1(마스크 컴퓨트 판: 보기 UBO + TLAS)
        ShaderResourceSet clusterViewSet;   // 세트 1 클러스터 판(보기 UBO + 클러스터 칸 + TLAS)
        ShaderModule countShader;     // 세기 판(머리말 "세기")
        ComputePipeline countPipeline;
        ShaderModule countClusterShader;
        ComputePipeline countClusterPipeline;
        StorageBuffer counter;        // 누적 광선 카운터
        ShaderResourceSet countSet;   // 세기 판 세트 0(단어 + 카운터 + 안내)
        const detail::GfxObject* countHandles[3]{};
        const detail::GfxObject* setHandles[8]{};   // 세트에 든 핸들(바뀌면 다시 만듦)
        const detail::GfxObject* clusterHandles[3]{};
        uint32_t viewIndex = 0;
        bool running = false;         // 이번 실행이 돎(update 가 정함)
        bool clustered = false;       // 이번 실행이 클러스터 판
        bool counting = false;        // 세기 판(setRayCounting)
        View3D* view = nullptr;
        SceneAccelBuilder* accel = nullptr;
    };
}

#endif // YR_RAY_SHADOW_MASK_H_
