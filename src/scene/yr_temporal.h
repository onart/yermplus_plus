#ifndef YR_TEMPORAL_H_
#define YR_TEMPORAL_H_

// 시간 기반 기법의 기록 핑퐁(spec-09c RT4a): 같은 꼴의 오프스크린 패스 둘을 프레임마다 번갈아 "이번에 그릴 것(current)"과 "지난 프레임
// 결과(previous)"로 씁니다. TAA(RT4b)·SSAO·SSR 의 시간 누적이 씁니다.
//   쓰는 법  노드(PassGraph) 하나를 두고 프레임마다 advance(옵션, 끊김) → node.setPass(history.current()) → 그 기록 콜백이 valid() 일 때만
//            previous().colorTarget(i) 를 세트에 넣어 읽습니다. 색 타깃은 sampledAfter 여야 합니다(다음 프레임에 읽으므로).
//   무효화  끊김(윗단이 View3D::cutHistory 를 부른 프레임에 cut = true), 크기·포맷·표본 수가 지난 advance 와 다름(패스를 다시 만듦), 처음,
//            invalidate(), 디바이스를 되살린 뒤 첫 advance(spec-62, 내용이 사라짐) — 그 프레임은 valid() 가 거짓입니다(읽는 쪽은 기록 없이 이번 값만 씀). 엔진은 끊김을 추측하지 않습니다.
//   메모리   패스 둘만큼(타깃 × 2). 지울 값·load 는 옵션 그대로입니다(보통 기록은 다 덮어 그리므로 DONT_CARE).
// tick 스레드 전용입니다.
//
// TAA(TemporalAA, spec-09c RT4b Q5): HDR 단계의 되풀이 섞기. 톤 매핑 앞, deferred 면 프로브 가산(ProbeIndirectLighting) 뒤입니다.
//   입력    setSources 의 이번 HDR 색(표본 1, sampledAfter)·깊이(역 Z)·모션(물리 픽셀, 지난 − 이번 — 깊이 선행 색 1 의 R·G 칸이나
//           gbufferMotion 첨부 3 의 G·B 칸, TemporalAAMotion), 모두 같은 크기. 투영 지터(View3D::setJitter)는 윗단이 켭니다.
//   결과    기록 핑퐁(TemporalHistory 를 이것이 쥠, RGBA16_FLOAT, 원본과 같은 크기). output() 은 다음 실행이 그릴 패스의 색 0 이라
//           그래프를 돌리기 전(윗단의 프레임 갱신)에 ToneMapper::setSource(&taa.output()) 를 프레임마다 부릅니다(번갈아 오는 두 텍스처는
//           세트를 맞바꿀 뿐 새로 만들지 않음). 기록 패스는 setSources 가 원본 크기로 만듭니다(크기가 같으면 그대로).
//   노드    setTarget 의 패스 노드(PassGraph). 이것이 그 노드의 key 자리 선행이고, 실행(tick)마다 기록을 넘겨(advance) 노드의 패스를
//           이번 기록 패스로 갈아 끼웁니다(노드를 만들 때 준 패스는 쓰지 않음 — 빈 핸들이어도 됨). 원본을 그리는 HDR 패스 노드는 윗단이
//           이 노드의 선행으로 둡니다(읽기 순서 — 그러면 보기 갱신도 기록보다 먼저라 끊김을 같은 프레임에 읽음).
//   섞기    taa.frag 머리말: 이웃 3×3 최근접 깊이 모션 재투영, Catmull-Rom(쌍선형 다섯 탭) 기록 읽기, YCoCg 분산 클리핑, 밝기 가중 —
//           손잡이 없이 늘 켬. 화면 밖에서 들어온 픽셀은 이번 값만. 손잡이는 섞음 계수(setBlend)·날카롭게 하기(setSharpen, 기본 끔 —
//           이미 읽은 3×3 으로 이번 색에 unsharp, 기록에도 섞임)·렌더 배율(setRenderScale, 업스케일 자리 — 1 만 받음).
//   기록    처음(만들기·크기 바뀜), 보기의 끊김(View3D::isHistoryCut — 보기 갱신이 cutHistory 를 쓴 프레임), invalidate 뒤 첫 프레임은 기록 없이
//           이번 값만 씁니다(historyUsed 거짓).
//   MSAA    보기(setView)의 타깃에 표본 수 > 1 이 있으면 조합 거절(spec-09c Q13): setView 는 조용히 false(INVALID_ARGUMENT·
//           TEMPORAL_MULTISAMPLE), 건 뒤 MSAA 로 바뀌면 실행이 한 번 알리고 그 프레임들은 그리지 않습니다.
//   수명    ToneMapper 와 같음(노드·보기 어느 쪽이 먼저 소멸해도 됨, 보기는 이것보다 오래 살아야 함 — 감지하지 않음).
//   셰이더  src/shaders/scene/taa.frag(정점은 tonemap.vert). 세트 0 = 텍스처 넷(이번 색·깊이·모션·기록) + 샘플러 둘(점·선형). 깊이 자리는
//           #pragma yr_depth_load(0, 1)(ShaderSetLayout::depthLoadTextures — WebGPU 가 unfilterable-float 로 묶어 깊이 텍스처를 받음).
//   메모리  기록 패스 둘(RGBA16_FLOAT × 원본 크기 × 2).

#include "../core/yr_exec_graph.h"
#include "../core/yr_gfx_pass.h"

#include <cstdint>

namespace yr {
    class View3D;

    class TemporalHistory {
    public:
        /// 이번 프레임으로 넘깁니다. options 의 크기·색·깊이 포맷·표본 수가 지난번과 다르거나 처음이면 패스 둘을 새로 만들고, cut 이거나
        /// invalidate 뒤면 기록을 버립니다(둘 다 valid() 거짓). 아니면 current·previous 를 바꿉니다. 색 타깃 중 sampledAfter 가 아닌 것이 있거나
        /// 색이 없으면 알린 뒤 false(아무것도 안 바꿈). 패스를 만들지 못하면 false(원인은 Graphics::lastResult·lastReason, 기록은 비움).
        bool advance(const RenderPassCreationOptions& options, bool cut);
        /// 이번 프레임에 그릴 패스(advance 전이면 빈 핸들).
        const RenderPass& current() const noexcept { return passes[index]; }
        /// 지난 프레임에 그린 패스. valid() 일 때만 내용이 지난 프레임 결과입니다.
        const RenderPass& previous() const noexcept { return passes[index ^ 1u]; }
        /// previous() 가 바로 앞 프레임의 결과인가(처음·끊김·다시 만듦·invalidate·디바이스를 되살린 뒤 첫 프레임은 거짓).
        bool valid() const noexcept { return historyValid; }
        /// 다음 advance 에서 기록을 버립니다(그 프레임 valid() 거짓).
        void invalidate() noexcept { dropNext = true; }

    private:
        RenderPass passes[2];
        RenderPassCreationOptions shape;   // 지금 패스 둘의 옵션(꼴 비교)
        uint32_t index = 0;
        bool made = false;
        bool historyValid = false;
        bool dropNext = false;
        uint32_t restores = 0;       // 지난 advance 때의 detail::deviceRestoreCount
    };

    /// TAA 가 모션을 읽을 칸(머리말 "TAA").
    enum class TemporalAAMotion : uint32_t {
        /// R·G: 깊이 선행 모션 판(depthNormalMotionPrepass·depthSurfaceMotionPrepass)의 색 1 RG16_FLOAT.
        RG,
        /// G·B: deferred gbufferMotion 의 첨부 3 RGBA16_FLOAT(R 은 금속도·모델).
        GB,
    };

    /// TAA 패스(머리말 "TAA"). 복사·이동하지 않습니다. tick 스레드 전용(record 는 기록 콜백). 실행 그래프 노드이고 ExecGraph 를 비공개로 잇습니다.
    class TemporalAA final : ExecGraph, public PassRecorder {
    public:
        TemporalAA() = default;
        /// 타깃 노드의 기록 콜백이 이것이면 비웁니다(그래프 연결은 ExecGraph 가 끊음).
        ~TemporalAA() override;
        TemporalAA(const TemporalAA&) = delete;
        TemporalAA& operator=(const TemporalAA&) = delete;

        /// 셰이더 모듈·샘플러(점·선형)를 만듭니다. 이미 만들었으면 true. 실패면 알린 뒤 false(DEVICE_LOST 는 조용히).
        bool create();
        bool isCreated() const noexcept { return static_cast<bool>(linearSampler); }

        /// 끊김·MSAA 를 읽을 보기(원본 HDR 패스에 그리는 보기). nullptr 이면 끊김을 보지 않습니다. 보기의 타깃에 표본 수 > 1 이 있으면
        /// 조합 거절: 조용히 false, INVALID_ARGUMENT·TEMPORAL_MULTISAMPLE(Graphics::lastReason), 아무것도 안 바꿈.
        bool setView(const View3D* view);
        /// 이번 HDR 색·깊이·모션 텍스처와 모션 칸. 모두 같은 크기여야 하고 만들기 전·빈 핸들·크기 다름·칸이 열거형 밖이면 알린 뒤 false.
        /// 크기가 처음이거나 바뀌면 기록 패스 둘을 그 크기로 만듭니다(다음 실행은 기록 없음). 만들지 못하면 false(Graphics::lastResult,
        /// 실행이 다시 만들어 봄). 세트는 실행이 만듭니다. 원본 패스를 다시 만들면(크기 바뀜) 새 텍스처로 다시 부릅니다.
        bool setSources(const Texture& color, const Texture& depth, const Texture& motion, TemporalAAMotion channels);

        /// 그릴 노드. 노드의 기록 콜백을 이것으로 하고 key 자리 선행에 이것을 겁니다(ToneMapper::setTarget 과 같은 규칙). 있던 타깃은 먼저
        /// 풉니다. nullptr·다른 기록 콜백은 알린 뒤 false. 노드의 패스는 실행마다 이것이 갈아 끼웁니다.
        bool setTarget(PassGraph* node, int key);
        /// setTarget 이 한 것을 풉니다(노드가 살아 있고 아직 이것이 선행일 때만 노드를 만짐). 타깃이 없으면 아무것도 하지 않습니다.
        void clearTarget();

        /// 다음 실행이 그릴 결과(기록 패스 색 0, 기록을 만들기 전이면 빈 핸들). 실행마다 두 텍스처를 번갈아 가리킵니다 — 그래프를 돌리기 전에
        /// 읽어 톤 매핑에 넘기면 그 프레임의 결과입니다.
        const Texture& output() const noexcept { return outputTexture; }
        /// 지난 기록(record)이 기록을 섞었나(처음·끊김·크기 바뀜·invalidate 뒤는 거짓).
        bool historyUsed() const noexcept { return usedHistory; }
        /// 다음 실행에서 기록을 버립니다.
        void invalidate() noexcept { history.invalidate(); }

        /// 이번 프레임 가중(0 < a ≤ 1, 유한). 잘못되면 알린 뒤 그대로 둠. 기본 0.1.
        void setBlend(float a);
        float getBlend() const noexcept { return blend; }
        /// 날카롭게 하기 세기(0 ~ 1). 잘못되면 알린 뒤 그대로 둠. 기본 0(끔).
        void setSharpen(float s);
        float getSharpen() const noexcept { return sharpen; }
        /// 렌더 배율(렌더 해상도 / 출력 — 업스케일 자리). 1 만 받고 그 밖은 알린 뒤 false.
        bool setRenderScale(float s);
        float getRenderScale() const noexcept { return 1.0f; }

        /// 공급. 노드가 부릅니다.
        void record(RenderPass& pass) override;

    private:
        /// 기록 넘기기·노드 패스 갈아 끼우기·세트·파이프라인 준비.
        void execute() override;
        /// 원본 크기로 기록 패스 둘을 만듦(다음 실행은 넘기지 않고 첫 패스에 그림).
        bool makeHistory();

        TemporalHistory history;
        ShaderModule vertexShader;
        ShaderModule fragmentShader;
        Sampler pointSampler;
        Sampler linearSampler;
        Texture color, depth, motion;
        TemporalAAMotion channels = TemporalAAMotion::RG;
        ShaderResourceSet sets[2];   // 기록 패스 둘 각각을 이번 패스로 할 때의 세트(지난 패스를 읽음)
        RenderPass setFor[2];        // sets[k] 를 만들 때의 이번 패스(기록을 다시 만들면 달라짐)
        Pipeline pipeline;
        TargetLayout pipelineLayout;
        Texture outputTexture;
        PassGraph* node = nullptr;
        const View3D* view = nullptr;
        int key = 0;
        int drawSet = -1;            // 이번 실행이 고른 세트(-1 이면 그리지 않음)
        float blend = 0.1f;
        float sharpen = 0.0f;
        bool usedHistory = false;
        bool msaaAlerted = false;
        bool historyMade = false;    // 기록 패스를 지금 원본 크기로 만듦
        bool skipAdvance = false;    // 막 만든 기록: 다음 실행은 넘기지 않음
        uint32_t historyWidth = 0, historyHeight = 0;
    };
}

#endif
