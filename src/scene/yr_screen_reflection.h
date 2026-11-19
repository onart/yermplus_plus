#ifndef YR_SCREEN_REFLECTION_H_
#define YR_SCREEN_REFLECTION_H_

// 화면 공간 반사(SSR, spec-09c RT4e Q8): 깊이 피라미드(Hi-Z)를 따라 반사 광선을 걸어 맞은 자리의 지난 프레임 HDR 색을 읽습니다. 결과는 반사색과
// 믿음이고, 읽는 쪽(Lit 판·deferred 합성 — RT4e-b)이 반사 = F × (rgb + (1 − a) × 대체)로 섞습니다(대체 = 반사 방향의 반구 환경광·프로브 조도,
// 사용자 2026-11-19). 이 노드는 프레넬을 곱하지 않습니다.
//
//   길      조각 셰이더 한 길(7 백엔드 같은 셰이더 — 피라미드 꼴만 판 둘). 이 노드 안의 패스 셋(각자 PassGraph, 이 노드의 선행 — 키
//           INTERNAL_KEY, 윗단 선행 키는 그보다 작게):
//             1 걷기     반 해상도 RGBA16_FLOAT(rgb = 믿음을 곱한 반사색, a = 믿음) — ssr_trace.frag(MIPS)·ssr_trace_atlas.frag(ATLAS)
//             2 시간 누적 반 해상도 RGBA16_FLOAT 기록 핑퐁(TemporalHistory) — ssr_temporal.frag
//             3 풀기     전체 해상도 RGBA16_FLOAT, 거칠기 흐림 + 깊이 인식 업샘플 + 거칠기 섞기 — ssr_resolve.frag(결과 output())
//           반 해상도 = 올림(입력 / 2), 반 텍셀 t 의 대표 픽셀 = min(2t + 1, 입력 − 1)(SSAO 와 같은 꼴). 좌표는 FragCoord 행 그대로(텍스처 메모리
//           행 — 백엔드마다 같은 걸음, spec-09c Q11).
//   걷기    대표 픽셀의 깊이(피라미드 수준 0)·표면(법선·거칠기)에서 거칠기 ≥ 문턱이면 쏘지 않음(믿음 0). 월드 점 P 를 법선 쪽으로 한 픽셀 폭만큼
//           띄운 점에서 반사 방향 R 로, 화면 공간(픽셀 xy + 저장 깊이 — 투영 뒤 직선이라 깊이도 선형)의 선분을 화면·깊이 0~1 안으로 자릅니다
//           (카메라 쪽 광선은 w 가 처음의 0.1 배가 되기 전에 끊음). 수준 0 에서 시작해, 칸의 가장 가까운 깊이(피라미드 NEAREST)보다 칸 안의
//           선분이 모두 앞이면 칸을 나가며 한 수준 올리고, 아니면 한 수준 내립니다. 수준 0 칸에서는: 칸에 들 때 광선이 면보다 앞(저장 깊이 ≥)이면
//           건넘, 이미 뒤면 뷰 깊이 차 ≤ 두께(setThickness)일 때만 맞음 — 둘 다 맞은 면의 법선이 광선을 마주할 때만(dot(R, n) < 0, 자기 면·뒷면
//           거름), 아니면 칸을 나가 계속. 걸음(반복) 상한 setMaxSteps, 다 쓰거나 선분 끝이면 빗나감(믿음 0).
//           맞으면 맞은 픽셀 가운데 + 그 픽셀의 모션(지난 − 이번)으로 지난 프레임 픽셀을 구해 history 를 쌍선형으로 읽고, 그 자리가 화면 밖이면
//           빗나감. 믿음 = 화면 가장자리 줄임(지난 자리의 가장 가까운 가장자리까지 거리 / (setEdgeFade × 크기) 를 0~1 로).
//   시간    2 단계: 대표 픽셀의 모션으로 지난 기록을 쌍선형으로 읽고, 이번 걷기 결과의 3 × 3 최소·최대로 자른 뒤 섞음 가중 setTemporalBlend(이번
//           값 쪽). 화면 밖·기록 없음(처음·크기 바뀜·끊김 — View3D::cutHistory·invalidate·지난 프레임에 돌지 않음)이면 이번 값만.
//   풀기    3 단계: 전체 해상도 픽셀마다 거칠기 r ≥ 문턱이면 0. 반 텍셀 좌표 u = (p − 1) / 2 둘레를 반지름 ρ = 2r / 문턱(반 텍셀)의 천막 무게
//           (축마다 max(0, 1 − |q − u| / (ρ + 1)) — ρ = 0 이면 쌍선형) × 깊이 맞음(1 − |대표 픽셀 뷰 깊이 − 뷰 깊이| / (0.05 × 뷰 깊이))으로
//           모으고(합이 0 에 가까우면 깊이가 가장 맞는 탭, 그것도 0 이면 무게가 가장 큰 탭), 거칠기 섞기 clamp((문턱 − r) / setRoughnessFade, 0, 1)
//           (폭 0 이면 1)을 곱합니다. rgb·a 모두 믿음을 곱한 값이라 섞어도 맞습니다.
//   입력    ScreenSpaceReflectionInput: 피라미드(NEAREST 로 만든 DepthPyramid — 수준 0 이 깊이, 이 노드가 깊이를 따로 받지 않음), 표면
//           (ScreenSpaceReflectionSurface 꼴), 모션(물리 픽셀, 지난 − 이번, TemporalAAMotion 칸), history(지난 프레임 HDR 색 — 크기는 무엇이든,
//           지난 픽셀 / 입력 크기로 읽음). 표면·모션은 피라미드 원본과 같은 크기, 표본 1. MSAA 면 피라미드 원본이 G9b 깊이 resolve 결과이고
//           표면·모션은 표본 0 꼴(spec-09c Q13). 피라미드의 원본·꼴이 바뀌면(크기 바뀜) setInput 을 다시 부릅니다.
//   보기    View3D::setScreenSpaceReflection 으로 보기 하나에 붙습니다(SSAO 와 같음 — 세트 1 버퍼는 첫 씬의 첫 조합 칸, 그 프레임에만 돎).
//   노드    그래프: 입력을 그린 노드 → 피라미드 → 이 노드(윗단이 피라미드를 키 < INTERNAL_KEY 선행으로) → 읽는 노드. history 를 그린 노드는
//           지난 프레임 것이라 선행이 아님.
//   포맷    RGBA16_FLOAT 렌더 타깃이 있어야 합니다. 없으면 create 가 조용히 false(UNSUPPORTED·FORMAT_COLOR_TARGET, 고르기는 윗단).
//   메모리  반 해상도 RGBA16_FLOAT × 3(걷기·기록 둘) + 전체 해상도 RGBA16_FLOAT 하나(memorySize).
//   스레드  tick 스레드 전용(record 는 기록 콜백).

#include "yr_depth_pyramid.h"
#include "yr_temporal.h"
#include "../core/yr_exec_graph.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"

#include <cstdint>
#include "../core/yr_unique_ptr.h"

namespace yr {
    class View3D;

    /// 표면 텍스처 꼴(머리말 "입력").
    enum class ScreenSpaceReflectionSurface : uint8_t {
        /// LitPipeline::depthSurfacePrepass·depthSurfaceMotionPrepass 의 색 0 RGBA16_FLOAT(팔면체 법선 xy, 거칠기, 금속도).
        SURFACE_PREPASS,
        /// deferred G 버퍼 첨부 2 RGBA8_UNORM(gbuffer.glsl 법선 12 + 12 비트, 거칠기). 금속도는 gbufferMotion 첨부 3 의 R(이 노드는 읽지 않음).
        GBUFFER,
    };

    /// 입력(머리말 "입력").
    struct ScreenSpaceReflectionInput {
        /// NEAREST 로 만든 깊이 피라미드(원본이 정해진 것). 이 노드는 주소만 듭니다.
        const DepthPyramid* pyramid = nullptr;
        /// 표면. 피라미드 원본과 같은 크기.
        Texture surface;
        ScreenSpaceReflectionSurface surfaceLayout = ScreenSpaceReflectionSurface::SURFACE_PREPASS;
        /// 모션(물리 픽셀, 지난 − 이번). 피라미드 원본과 같은 크기.
        Texture motion;
        TemporalAAMotion motionChannels = TemporalAAMotion::RG;
        /// 지난 프레임 HDR 색(쌍선형으로 읽음).
        Texture history;
    };

    /// SSR 노드(머리말). 복사·이동하지 않습니다.
    class ScreenSpaceReflection final : public ExecGraph {
    public:
        /// 안의 패스 노드가 이 노드의 선행으로 들어가는 키(윗단 선행 키는 이보다 작게).
        static constexpr int INTERNAL_KEY = 1 << 24;

        ScreenSpaceReflection();
        /// 보기에서 떼어냅니다(View3D::setScreenSpaceReflection(nullptr) 와 같음).
        ~ScreenSpaceReflection() override;
        ScreenSpaceReflection(const ScreenSpaceReflection&) = delete;
        ScreenSpaceReflection& operator=(const ScreenSpaceReflection&) = delete;

        /// 셰이더·파이프라인·샘플러를 만듭니다(걷기는 피라미드 꼴 둘 다). 이미 만들었으면 true. RGBA16_FLOAT 렌더 타깃이 없으면 조용히 false
        /// (머리말 "포맷"), 그 밖의 실패는 알린 뒤 false(DEVICE_LOST 는 조용히).
        bool create();
        bool isCreated() const noexcept { return static_cast<bool>(resolvePipeline); }

        /// 입력(머리말 "입력"). 크기가 처음이거나 바뀌면 패스 셋을 그 크기로 새로 만들고(기록 없음, output() 핸들이 바뀜) 같으면 세트만 다시
        /// 만듭니다. 피라미드가 없고 표면·모션·history 가 모두 비면 자원을 놓습니다. 만들기 전·일부만 빔·피라미드에 원본이 없거나 NEAREST 가
        /// 아님·크기 다름·꼴이나 모션 칸이 열거형 밖이면 알린 뒤 false(그대로 둠). 패스·세트를 만들지 못하면 false(Graphics::lastResult, 자원을 놓음).
        bool setInput(const ScreenSpaceReflectionInput& input);
        const ScreenSpaceReflectionInput& getInput() const noexcept { return input; }

        /// 걸음(반복) 상한(1 ~ 256). 밖이면 알린 뒤 그대로 둠. 기본 32.
        void setMaxSteps(uint32_t steps);
        uint32_t getMaxSteps() const noexcept { return maxSteps; }
        /// 이미 면 뒤로 든 광선을 맞음으로 칠 뷰 깊이 차(월드 단위, > 0, 유한). 잘못되면 알린 뒤 그대로 둠. 기본 0.1.
        void setThickness(float thickness);
        float getThickness() const noexcept { return thickness; }
        /// 거칠기 문턱(0 < c ≤ 1). 이 이상이면 쏘지 않고 대체로 넘김. 잘못되면 알린 뒤 그대로 둠. 기본 0.4.
        void setRoughnessCutoff(float cutoff);
        float getRoughnessCutoff() const noexcept { return roughnessCutoff; }
        /// 문턱 아래 섞는 폭(0 ≤ w ≤ 1, 0 이면 섞지 않음). 잘못되면 알린 뒤 그대로 둠. 기본 0.1.
        void setRoughnessFade(float width);
        float getRoughnessFade() const noexcept { return roughnessFade; }
        /// 화면 가장자리에서 줄이는 폭(크기의 비율, 0 < f ≤ 0.5). 잘못되면 알린 뒤 그대로 둠. 기본 0.1.
        void setEdgeFade(float fraction);
        float getEdgeFade() const noexcept { return edgeFade; }
        /// 시간 누적의 이번 값 가중(0 < a ≤ 1 — 1 이면 누적 없음). 잘못되면 알린 뒤 그대로 둠. 기본 0.1.
        void setTemporalBlend(float a);
        float getTemporalBlend() const noexcept { return blend; }

        /// 결과(전체 해상도 RGBA16_FLOAT, rgb = 믿음을 곱한 반사색, a = 믿음, 입력과 같은 크기). 입력 전이면 빈 핸들. 크기가 바뀌면 핸들이 바뀝니다.
        const Texture& output() const noexcept { return outputTexture; }
        /// 반 해상도 크기(입력이 없으면 0).
        uint32_t traceWidth() const noexcept { return halfWidth; }
        uint32_t traceHeight() const noexcept { return halfHeight; }
        /// 지난 실행이 기록을 섞었나(머리말 "시간"의 기록 없음 조건이면 거짓).
        bool historyUsed() const noexcept { return usedHistory; }
        /// 다음 실행에서 기록을 버립니다.
        void invalidate() noexcept { history.invalidate(); }
        /// 들고 있는 GPU 자원의 바이트 합(머리말 "메모리"). 만들 때 준 크기로 셉니다.
        uint64_t memorySize() const;

    private:
        friend class View3D;
        /// 안의 패스 노드 하나(단계 0 걷기 · 1 시간 · 2 풀기).
        struct StageNode final : PassRecorder {
            ScreenSpaceReflection* owner = nullptr;
            uint32_t stage = 0;
            UniquePtr<PassGraph> node;
            void record(RenderPass& pass) override;
        };
        /// 보기 갱신(View3D, tick)이 부름: 세트 1 버퍼·칸·끊김. 빈 버퍼면 이번 프레임은 돌지 않습니다.
        void update(const UniformBuffer& viewBuffer, uint32_t slot, bool cut);
        /// 이번 프레임 실행을 닫음(안의 노드가 다 기록한 뒤).
        void execute() override;
        /// 입력 크기로 패스 셋과 기록을 만듦.
        bool fit();
        /// 입력·패스를 읽는 세트 0 을 다시 만듦.
        bool makeSets();
        /// 자원을 모두 놓음.
        void release();

        ScreenSpaceReflectionInput input;
        uint32_t maxSteps = 32;
        float thickness = 0.1f;
        float roughnessCutoff = 0.4f;
        float roughnessFade = 0.1f;
        float edgeFade = 0.1f;
        float blend = 0.1f;
        ShaderModule vertexShader, traceShader, traceAtlasShader, temporalShader, resolveShader;
        Pipeline tracePipeline, traceAtlasPipeline, temporalPipeline, resolvePipeline;
        Sampler pointSampler, linearSampler;
        StageNode stages[3];
        TemporalHistory history;
        RenderPassCreationOptions historyShape;   // 기록 패스 꼴(advance 에 그대로)
        RenderPass historyPasses[2];       // 기록 패스 둘(만든 직후 이번·지난 — 세트 칸 고르기)
        ShaderResourceSet traceSet;
        ShaderResourceSet temporalSets[2];     // [k] = historyPasses[k] 가 이번 패스일 때(지난 것을 읽음)
        ShaderResourceSet resolveSets[2];      // [k] = historyPasses[k] 를 읽음
        ShaderResourceSet viewSets[2];         // 걷기·풀기의 세트 1(보기 UBO, 동적)
        const detail::GfxObject* viewBufferHandle = nullptr;   // viewSets 를 만든 버퍼
        const detail::GfxObject* traceShaderHandle = nullptr;  // viewSets[0] 을 만든 걷기 셰이더(피라미드 꼴)
        Texture outputTexture;
        uint32_t width = 0, height = 0, halfWidth = 0, halfHeight = 0;
        uint32_t viewSlot = 0;
        uint32_t current = 0;              // 이번 기록 칸(temporalSets·resolveSets 번호)
        bool atlas = false;                // 피라미드가 ATLAS 꼴(걷기 판 고르기)
        bool running = false;              // 이번 프레임에 돎(update 가 켜고 execute 가 끔)
        bool fresh = false;                // 기록을 막 만듦: 다음 갱신은 넘기지 않고 첫 패스에 그림(기록 없음)
        bool usedHistory = false;
        View3D* view = nullptr;
    };
}

#endif // YR_SCREEN_REFLECTION_H_
