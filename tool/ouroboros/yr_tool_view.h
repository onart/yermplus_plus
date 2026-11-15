#ifndef YR_TOOL_VIEW_H_
#define YR_TOOL_VIEW_H_

// 뷰포트의 장 그리기(spec-17 T2 P8, T3). 게임 렌더러(S)를 그대로 쓰고 툴 그리기(격자·윤곽·아이콘·기즈모)는 ViewOverlay 입니다.
//   카메라   툴 카메라(T3 P1 — ToolCamera, 세로 시야 60°, near 0.1, 무한 far)가 기본. "장 카메라로 보기"면 장의 첫 Camera 부품(칸 번호 순),
//            없으면 고정 기본 카메라((0, 3, 6) 에서 원점 — T2 그대로). 고른 카메라는 lens() 로 읽습니다(고르기·기즈모 셈).
//   머티리얼 빌트인 등록의 형식은 엔진 LitMaterial 로 고정(게임 머티리얼 형식은 나중). 머티리얼이 없는 항목(기본 도형 등)은 툴의 회색
//            LitMaterial 로 보여 줍니다(툴만 — 장 파일에는 쓰지 않음).
//   빛       장의 Light 그대로 + 툴이 거는 엷은 반구 환경광(값은 툴 안에 고정, 빛 없는 장도 모양이 보이게).
// 패스는 RGBA8(뷰포트 성분이 그림으로 씀 — 겹그리기가 빌려 이어 그림) + 깊이 D32(저장·sampledAfter — 겹그리기가 읽음), LitPipeline TONEMAPPED.

#include <cstdint>
#include "../../src/core/yr_unique_ptr.h"

#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_stage.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_scene.h"
#include "yr_tool_camera.h"

namespace yr::tool {

    class StageView {
    public:
        /// 뷰포트 지우기 색(장의 바탕).
        static constexpr float CLEAR[4] = { 0.16f, 0.18f, 0.22f, 1.0f };

        StageView();
        ~StageView();
        StageView(const StageView&) = delete;
        StageView& operator=(const StageView&) = delete;

        /// 파이프라인·기본 머티리얼·환경광·기본 카메라. 실패면 false.
        bool create();
        Scene3D<>& scene() noexcept { return scene_; }
        const LitPipeline& lit() const noexcept { return lit_; }

        /// 뷰포트 픽셀 크기로 패스 노드를 새로 만듭니다(보기가 그 노드에 기록). 옛 노드는 이 부름 뒤에 놓으십시오(old 로 넘김 —
        /// 선행으로 건 쪽이 새 노드로 바꾼 다음). 실패면 nullptr.
        PassGraph* resize(uint32_t width, uint32_t height, UniquePtr<PassGraph>* old);
        PassGraph* node() const noexcept { return node_.get(); }

        /// 지금 보기 카메라(frame 이 고른 것).
        struct Lens {
            /// 카메라 전역 행렬(위치·회전, 장 카메라면 노드의 것 그대로).
            cmat4 global;
            bool perspective = true;
            float fovY = 1.04719755f, zNear = 0.1f;
            /// 무한이면 INFINITY.
            float zFar = INFINITY;
            /// 직교 세로 높이.
            float height = 10.0f;
        };
        /// 툴 카메라의 세로 시야·near.
        static constexpr float TOOL_FOV = 1.04719755f, TOOL_NEAR = 0.1f;

        /// 그리기 전 매 프레임: 카메라를 고르고 머티리얼 없는 항목에 기본 머티리얼을 겁니다. tool 이 있으면 툴 카메라, 없으면
        /// 장의 첫 Camera(없으면 기본). 장의 카메라를 쓰면 true.
        bool frame(const Stage& stage, const ToolCamera* tool);
        const Lens& lens() const noexcept { return lens_; }

    private:
        Scene3D<> scene_;
        View3D view_;
        LitPipeline lit_;
        LitMaterial gray_;
        Transform3D<> fallback_;
        /// 툴 카메라의 말단.
        Transform3D<> toolTransform_;
        Lens lens_;
        UniquePtr<PassGraph> node_;
        /// 지금 보기 카메라가 붙은 장 카메라의 Transform(없으면 기본).
        const void* attached_ = nullptr;
    };
}

#endif // YR_TOOL_VIEW_H_
