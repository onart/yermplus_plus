#ifndef YR_CONTACT_SHADOW_H_
#define YR_CONTACT_SHADOW_H_

// 접촉 그림자(spec-09c RT4f Q9): 그림자 맵이 치우침·해상도로 놓치는 짧은 가림을 화면 공간의 짧은 광선으로 구해 그림자 맵 가시성에 곱합니다
// (그림자 맵 × 접촉 그림자 — LitShadowMode::SHADOW_MAP 판만, RAY_QUERY·RAY_MASK 와는 조합 거절 GfxReason::CONTACT_RAY_SHADOW). 읽는 쪽은
// Lit 판·deferred 조명 판의 LitScreenSpace::CONTACT_SHADOW(yr_lit.h 머리말 "화면 공간"·"접촉 판 deferred").
//
//   길      조각 셰이더 한 길(7 백엔드 같은 셰이더, 사용자 2026-11-20 (가)): 전체 해상도 패스 하나(PassGraph, 이 노드의 선행 — 키 INTERNAL_KEY,
//           윗단 선행 키는 그보다 작게)가 RGBA8_UNORM 마스크에 채널마다 빛 하나의 가시성(0 = 가림, 1 = 열림)을 씁니다 — contact_shadow.frag
//           (정점 tonemap.vert). 시간 누적은 없습니다(걸음 위치를 흔들지 않아 프레임마다 같은 값). 좌표는 FragCoord 행 그대로(텍스처 메모리 행 —
//           SSAO 와 같음, 백엔드마다 같은 걸음).
//   빛      보기 갱신이 고른 빛 순서(빛 번호)로 접촉 그림자를 받는 빛(SceneLightBase::setContactShadow — 기본 BY_TYPE 은 방향광만)에 채널 0~3 을
//           줍니다(빛 블록 spot.w = 칸 수 + 8 × (채널 + 1), yr_scene.h 머리말 "접촉"). 다섯째부터는 채널 없이(접촉 그림자 없음) 보기마다 한 번
//           알립니다. 채널을 받지 않은 마스크 채널은 1 입니다.
//   걷기    픽셀의 깊이(먼 면 0 이면 모두 1)에서 월드 점 P 와 법선 n(입력 부호화). 채널을 가진 빛마다 빛 쪽 l(방향광은 −방향, 점·스폿은 빛 위치
//           쪽)이 뒷면(n · l ≤ 0)이면 1(그림자 맵·n · l 이 이미 0). 아니면 S = P + n × setNormalOffset 에서 l 로 길이 L = setLength(점·스폿은 빛까지
//           거리로 자름)를 setStepCount 걸음으로 나눠 k = 1 … 걸음 수의 월드 점 Q_k = S + l × L × k / 걸음 수 를 투영합니다. 카메라 뒤(w ≤ 0)·
//           화면 밖이면 멈춤(열림), 제 픽셀·먼 면 픽셀은 건너뜀. 그 픽셀의 면(저장 깊이 → 월드, 픽셀 가운데)의 뷰 깊이 z_s 와 Q_k 의 뷰 깊이 z_q 로
//           0 < z_q − z_s < setThickness 이면 가림(0)이고 멈춤. 다 걸으면 열림(1). 값은 0·1 둘뿐입니다(흐림 없음).
//   입력    ContactShadowInput: 깊이(역 Z 저장 깊이, 먼 면 0) + 법선(ProbeNormalEncoding — SSAO 와 같은 배치 입력 계약). 둘 다 같은 크기, 표본 1.
//           MSAA 면 G9b 깊이 resolve 결과(SAMPLE_ZERO, 법선은 표본 0 꼴 — spec-09c Q13). 깊이 읽기는 texelFetch 뿐(WebGPU 는 #pragma yr_depth_load).
//   보기    View3D::setContactShadow 로 보기 하나에 붙습니다(SSAO 와 같음 — 세트 1 버퍼는 첫 씬의 첫 조합 칸이고 빛 블록까지 읽음, 그 프레임에만 돎).
//   노드    그래프: 입력을 그린 노드(보기가 addTarget) → 이 노드(윗단이 그 노드를 키 < INTERNAL_KEY 선행으로) → 읽는 노드(주 패스·조명 패스).
//   읽는 계약 output() 을 읽는 쪽이 gl_FragCoord 픽셀 그대로 읽으므로 읽는 패스는 입력과 같은 크기여야 합니다(감지하지 않음). 반투명 면은 뒤
//           불투명 면의 값을 읽습니다(알려진 틀림, SSAO 와 같음).
//   메모리  전체 해상도 RGBA8 하나 + 손잡이 UBO 32 바이트(memorySize 는 마스크만).
//   스레드  tick 스레드 전용(record 는 기록 콜백).

#include "yr_probe_gi.h"
#include "../core/yr_exec_graph.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"

#include <cstdint>
#include "../core/yr_unique_ptr.h"

namespace yr {
    class View3D;

    /// 입력(머리말 "입력").
    struct ContactShadowInput {
        /// 깊이(역 Z, 저장 깊이 0~1, 먼 면 0). 패스 깊이 타깃의 sampledAfter 텍스처.
        Texture depth;
        /// 법선. depth 와 같은 크기.
        Texture normal;
        ProbeNormalEncoding encoding = ProbeNormalEncoding::OCTAHEDRAL;
    };

    /// 접촉 그림자 노드(머리말). 복사·이동하지 않습니다.
    class ContactShadow final : public ExecGraph {
    public:
        /// 안의 패스 노드가 이 노드의 선행으로 들어가는 키(윗단 선행 키는 이보다 작게).
        static constexpr int INTERNAL_KEY = 1 << 24;

        ContactShadow();
        /// 보기에서 떼어냅니다(View3D::setContactShadow(nullptr) 와 같음).
        ~ContactShadow() override;
        ContactShadow(const ContactShadow&) = delete;
        ContactShadow& operator=(const ContactShadow&) = delete;

        /// 셰이더·파이프라인·샘플러·손잡이 UBO 를 만듭니다. 이미 만들었으면 true. 실패는 알린 뒤 false(DEVICE_LOST 는 조용히).
        bool create();
        bool isCreated() const noexcept { return static_cast<bool>(pipeline); }

        /// 입력(머리말 "입력"). 크기가 처음이거나 바뀌면 패스를 그 크기로 새로 만들고(output() 핸들이 바뀜) 같으면 세트만 다시 만듭니다. 깊이·법선이
        /// 모두 비면 자원을 놓습니다. 만들기 전·하나만 빔·크기 다름·부호화가 열거형 밖이면 알린 뒤 false(그대로 둠). 패스·세트를 만들지 못하면
        /// false(Graphics::lastResult, 자원을 놓음).
        bool setInput(const ContactShadowInput& input);
        const ContactShadowInput& getInput() const noexcept { return input; }

        /// 빛 쪽으로 걷는 길이(월드 단위, > 0, 유한). 잘못되면 알린 뒤 그대로 둠. 기본 0.1.
        void setLength(float length);
        float getLength() const noexcept { return length; }
        /// 걸음 수(1 ~ 64). 밖이면 알린 뒤 그대로 둠. 기본 16.
        void setStepCount(uint32_t steps);
        uint32_t getStepCount() const noexcept { return steps; }
        /// 가림으로 칠 뷰 깊이 차(월드 단위, > 0, 유한 — 이보다 깊으면 뒤로 지나간 것). 잘못되면 알린 뒤 그대로 둠. 기본 0.02.
        void setThickness(float thickness);
        float getThickness() const noexcept { return thickness; }
        /// 걷기 시작점을 법선 쪽으로 띄우는 거리(월드 단위, ≥ 0, 유한 — 제 면 그림자를 막음). 잘못되면 알린 뒤 그대로 둠. 기본 0.01.
        void setNormalOffset(float offset);
        float getNormalOffset() const noexcept { return normalOffset; }

        /// 결과(전체 해상도 RGBA8_UNORM, 채널마다 빛 하나의 가시성 — 머리말 "빛", 입력과 같은 크기). 입력 전이면 빈 핸들. 크기가 바뀌면 핸들이 바뀝니다.
        const Texture& output() const noexcept { return outputTexture; }
        /// 들고 있는 GPU 자원의 바이트 합(머리말 "메모리"). 만들 때 준 크기로 셉니다.
        uint64_t memorySize() const;

    private:
        friend class View3D;
        /// 안의 패스 노드.
        struct StageNode final : PassRecorder {
            ContactShadow* owner = nullptr;
            UniquePtr<PassGraph> node;
            void record(RenderPass& pass) override;
        };
        /// 보기 갱신(View3D, tick)이 부름: 세트 1 버퍼·칸. 빈 버퍼면 이번 프레임은 돌지 않습니다. 손잡이 UBO 도 여기서 씁니다.
        void update(const UniformBuffer& viewBuffer, uint32_t slot);
        /// 이번 프레임 실행을 닫음(안의 노드가 기록한 뒤).
        void execute() override;
        /// 자원을 모두 놓음(셰이더·파이프라인·UBO 는 둠).
        void release();

        ContactShadowInput input;
        float length = 0.1f;
        uint32_t steps = 16;
        float thickness = 0.02f;
        float normalOffset = 0.01f;
        ShaderModule vertexShader, fragmentShader;
        Pipeline pipeline;
        Sampler pointSampler;
        UniformBuffer params;              // 손잡이(contact_shadow_layout.glsl ContactShadowParams)
        StageNode stage;
        ShaderResourceSet inputSet;        // 세트 0: 손잡이 UBO·깊이·법선·점 샘플러
        ShaderResourceSet viewSet;         // 세트 1: 보기 UBO(동적)
        const detail::GfxObject* viewBufferHandle = nullptr;   // viewSet 을 만든 버퍼
        Texture outputTexture;
        uint32_t width = 0, height = 0;
        uint32_t viewSlot = 0;
        bool running = false;              // 이번 프레임에 돎(update 가 켜고 execute 가 끔)
        View3D* view = nullptr;
    };
}

#endif // YR_CONTACT_SHADOW_H_
