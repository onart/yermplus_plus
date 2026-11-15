#ifndef YR_AMBIENT_OCCLUSION_H_
#define YR_AMBIENT_OCCLUSION_H_

// 화면 공간 가림(SSAO, spec-09c RT4d Q7): GTAO 로 픽셀마다 가림(0 = 다 가림, 1 = 열림)을 구해 간접광(반구 환경광·프로브 GI)에만 곱합니다
// (직접광에는 곱하지 않음 — 이중 그림자를 막음). 굽힌 법선은 없습니다. 읽는 쪽(Lit 판·deferred 합성)은 RT4d-b 몫입니다.
//
//   길      조각 셰이더 한 길(사용자 2026-11-15): 7 백엔드가 같은 셰이더로 짓습니다(컴퓨트 갈래 없음). 이 노드 안의 패스 넷(각자 PassGraph,
//           이 노드의 선행 — 키 INTERNAL_KEY, 윗단 선행 키는 그보다 작게):
//             1 GTAO     반 해상도 RG16_FLOAT(x = 가림, y = 뷰 공간 깊이, 먼 면 0) — ao_gtao.frag
//             2 흐림     반 해상도 RG16_FLOAT, 5 × 5 깊이 가중(상대 깊이 문턱 5 %) — ao_blur.frag
//             3 시간 누적 반 해상도 RG16_FLOAT 기록 핑퐁(TemporalHistory) — ao_temporal.frag
//             4 업샘플   전체 해상도 R8_UNORM, 깊이 인식 4 탭 — ao_upsample.frag(결과 output())
//           반 해상도 = 올림(입력 / 2). 반 텍셀 t 의 대표 픽셀 = min(2t + 1, 입력 − 1)(RTD 마스크 HALF 와 같은 꼴). 좌표는 FragCoord 행 그대로
//           (텍스처 메모리 행 — 클립 규약이 투영에서 맞추므로 백엔드마다 같은 무늬·같은 표본, spec-09c Q11).
//   GTAO    방향 2(조각 수, 고정)·걸음 setStepCount(한쪽마다)·반지름 setRadius(월드 단위)·끝 40 % 에서 가림이 0 으로 줄어듦. 화면 반지름이
//           1 픽셀보다 작으면 열림(1), 128 픽셀에서 자름. 잡음은 정수 해시(반 텍셀, 잡음 번호)로 조각 각·걸음 위치를 돌립니다.
//           잡음 번호 = 보기 갱신마다 1 씩(0 부터, 64 에서 돎). 가림 값은 기울어진 면에서 1 을 넘을 수 있어(GTAO 식) 업샘플 전에는 자르지 않습니다.
//   시간    3 단계: 대표 픽셀의 모션으로 지난 기록을 쌍선형으로 읽어 섞음 가중 setTemporalBlend(이번 값 쪽, 기본 0.1). 화면 밖·기록의 뷰 깊이가
//           10 % 넘게 다름(가려졌다 드러남)·기록 없음(처음·크기 바뀜·끊김 — View3D::cutHistory·invalidate·지난 프레임에 돌지 않음)이면 이번 값만.
//   입력    AmbientOcclusionInput: 깊이(역 Z 저장 깊이, 먼 면 0) + 법선(ProbeNormalEncoding — 프로브 GI·광선 마스크와 같은 배치 입력 계약) + 모션
//           (물리 픽셀, 지난 − 이번, TemporalAAMotion 칸). 모두 같은 크기, 표본 1. MSAA 면 G9b 깊이 resolve 결과를 줍니다(모드는 SAMPLE_ZERO 가
//           모든 백엔드에서 됨 — 법선·모션은 표본 0 과 같은 꼴, spec-09c Q13). 깊이 읽기는 texelFetch 뿐(WebGPU 는 #pragma yr_depth_load).
//   보기    View3D::setAmbientOcclusion 으로 보기 하나에 붙습니다. 보기 갱신이 세트 1 버퍼(첫 씬의 첫 조합 칸 — 입력을 그린 패스의 조합이어야 함,
//           감지하지 않음)와 끊김을 이 노드에 주고, 이 노드는 그 프레임에만 돕니다(보기가 갱신하지 않은 프레임은 그리지 않음).
//   노드    그래프: 입력을 그린 노드(보기가 addTarget) → 이 노드(윗단이 그 노드를 키 < INTERNAL_KEY 선행으로) → 읽는 노드. 패스 넷은 안에서
//           만듭니다(setInput 이 입력 크기로, 같은 크기면 세트만).
//   포맷    RG16_FLOAT 렌더 타깃이 있어야 합니다(GLES3 EXT_color_buffer_half_float·WebGL2 EXT_color_buffer_float). 없으면 create 가 조용히 false
//           (UNSUPPORTED·FORMAT_COLOR_TARGET, 고르기는 윗단 — Graphics::supportsFormat).
//   메모리  반 해상도 RG16_FLOAT × 4(GTAO·흐림·기록 둘) + 전체 해상도 R8 하나(memorySize).
//   스레드  tick 스레드 전용(record 는 기록 콜백).

#include "yr_probe_gi.h"
#include "yr_temporal.h"
#include "../core/yr_exec_graph.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"

#include <cstdint>
#include "../core/yr_unique_ptr.h"

namespace yr {
    class View3D;

    /// 입력(머리말 "입력").
    struct AmbientOcclusionInput {
        /// 깊이(역 Z, 저장 깊이 0~1, 먼 면 0). 패스 깊이 타깃의 sampledAfter 텍스처.
        Texture depth;
        /// 법선. depth 와 같은 크기.
        Texture normal;
        ProbeNormalEncoding encoding = ProbeNormalEncoding::OCTAHEDRAL;
        /// 모션(물리 픽셀, 지난 − 이번). depth 와 같은 크기.
        Texture motion;
        TemporalAAMotion motionChannels = TemporalAAMotion::RG;
    };

    /// SSAO 노드(머리말). 복사·이동하지 않습니다.
    class AmbientOcclusion final : public ExecGraph {
    public:
        /// 안의 패스 노드가 이 노드의 선행으로 들어가는 키(윗단 선행 키는 이보다 작게).
        static constexpr int INTERNAL_KEY = 1 << 24;

        AmbientOcclusion();
        /// 보기에서 떼어냅니다(View3D::setAmbientOcclusion(nullptr) 와 같음).
        ~AmbientOcclusion() override;
        AmbientOcclusion(const AmbientOcclusion&) = delete;
        AmbientOcclusion& operator=(const AmbientOcclusion&) = delete;

        /// 셰이더·파이프라인·샘플러를 만듭니다. 이미 만들었으면 true. RG16_FLOAT 렌더 타깃이 없으면 조용히 false(머리말 "포맷"), 그 밖의 실패는
        /// 알린 뒤 false(DEVICE_LOST 는 조용히).
        bool create();
        bool isCreated() const noexcept { return static_cast<bool>(upsamplePipeline); }

        /// 입력(머리말 "입력"). 크기가 처음이거나 바뀌면 패스 넷을 그 크기로 새로 만들고(기록 없음, output() 핸들이 바뀜) 같으면 세트만 다시
        /// 만듭니다. 깊이·법선·모션이 모두 비면 자원을 놓습니다. 만들기 전·일부만 빔·크기 다름·부호화나 모션 칸이 열거형 밖이면 알린 뒤 false
        /// (그대로 둠). 패스·세트를 만들지 못하면 false(Graphics::lastResult, 자원을 놓음).
        bool setInput(const AmbientOcclusionInput& input);
        const AmbientOcclusionInput& getInput() const noexcept { return input; }

        /// 반지름(월드 단위, > 0, 유한). 잘못되면 알린 뒤 그대로 둠. 기본 0.5.
        void setRadius(float radius);
        float getRadius() const noexcept { return radius; }
        /// 한쪽 걸음 수(1 ~ 16). 밖이면 알린 뒤 그대로 둠. 기본 4.
        void setStepCount(uint32_t steps);
        uint32_t getStepCount() const noexcept { return steps; }
        /// 시간 누적의 이번 값 가중(0 < a ≤ 1, 유한 — 1 이면 누적 없음). 잘못되면 알린 뒤 그대로 둠. 기본 0.1.
        void setTemporalBlend(float a);
        float getTemporalBlend() const noexcept { return blend; }

        /// 결과(전체 해상도 R8_UNORM 가림, 입력과 같은 크기). 입력 전이면 빈 핸들. 크기가 바뀌면 핸들이 바뀝니다.
        const Texture& output() const noexcept { return outputTexture; }
        /// 반 해상도 크기(입력이 없으면 0).
        uint32_t aoWidth() const noexcept { return halfWidth; }
        uint32_t aoHeight() const noexcept { return halfHeight; }
        /// 지난 실행이 기록을 섞었나(머리말 "시간"의 기록 없음 조건이면 거짓). 픽셀마다의 거절(화면 밖·깊이 다름)은 보지 않습니다.
        bool historyUsed() const noexcept { return usedHistory; }
        /// 다음 실행에서 기록을 버립니다.
        void invalidate() noexcept { history.invalidate(); }
        /// 들고 있는 GPU 자원의 바이트 합(머리말 "메모리"). 만들 때 준 크기로 셉니다.
        uint64_t memorySize() const;

    private:
        friend class View3D;
        /// 안의 패스 노드 하나(단계 0 GTAO · 1 흐림 · 2 시간 · 3 업샘플).
        struct StageNode final : PassRecorder {
            AmbientOcclusion* owner = nullptr;
            uint32_t stage = 0;
            UniquePtr<PassGraph> node;
            void record(RenderPass& pass) override;
        };
        /// 보기 갱신(View3D, tick)이 부름: 세트 1 버퍼·칸·끊김. 빈 버퍼면 이번 프레임은 돌지 않습니다.
        void update(const UniformBuffer& viewBuffer, uint32_t slot, bool cut);
        /// 이번 프레임 실행을 닫음(안의 노드가 다 기록한 뒤).
        void execute() override;
        /// 입력 크기로 패스 넷과 기록을 만듦.
        bool fit();
        /// 입력·패스를 읽는 세트 0 을 다시 만듦.
        bool makeSets();
        /// 자원을 모두 놓음.
        void release();

        AmbientOcclusionInput input;
        float radius = 0.5f;
        uint32_t steps = 4;
        float blend = 0.1f;
        ShaderModule vertexShader, gtaoShader, blurShader, temporalShader, upsampleShader;
        Pipeline gtaoPipeline, blurPipeline, temporalPipeline, upsamplePipeline;
        Sampler pointSampler, linearSampler;
        StageNode stages[4];
        TemporalHistory history;
        RenderPassCreationOptions historyShape;   // 기록 패스 꼴(advance 에 그대로)
        RenderPass historyPasses[2];       // 기록 패스 둘(만든 직후 이번·지난 — 세트 칸 고르기)
        ShaderResourceSet gtaoSet, blurSet;
        ShaderResourceSet temporalSets[2];     // [k] = historyPasses[k] 가 이번 패스일 때(지난 것을 읽음)
        ShaderResourceSet upsampleSets[2];     // [k] = historyPasses[k] 를 읽음
        ShaderResourceSet viewSets[2];         // GTAO·업샘플의 세트 1(보기 UBO, 동적)
        const detail::GfxObject* viewBufferHandle = nullptr;   // viewSets 를 만든 버퍼
        Texture outputTexture;
        uint32_t width = 0, height = 0, halfWidth = 0, halfHeight = 0;
        uint32_t viewSlot = 0;
        uint32_t noise = 0;                // 이번 잡음 번호(머리말 "GTAO")
        uint32_t nextNoise = 0;
        uint32_t current = 0;              // 이번 기록 칸(temporalSets·upsampleSets 번호)
        bool running = false;              // 이번 프레임에 돎(update 가 켜고 execute 가 끔)
        bool fresh = false;                // 기록을 막 만듦: 다음 갱신은 넘기지 않고 첫 패스에 그림(기록 없음)
        bool usedHistory = false;
        View3D* view = nullptr;
    };
}

#endif // YR_AMBIENT_OCCLUSION_H_
