#ifndef YR_TOOL_VIEW_H_
#define YR_TOOL_VIEW_H_

// 뷰포트의 장 그리기(spec-17 T2, P8). 게임 렌더러(S)를 그대로 쓰고 조작·고르기는 T3 입니다.
//   카메라   장의 첫 Camera 부품(칸 번호 순), 없으면 고정 기본 카메라 — (0, 3, 6) 에서 원점, 세로 시야 60°, near 0.1, 무한 far.
//   머티리얼 빌트인 등록의 형식은 엔진 LitMaterial 로 고정(게임 머티리얼 형식은 나중). 머티리얼이 없는 항목(기본 도형 등)은 툴의 회색
//            LitMaterial 로 보여 줍니다(툴만 — 장 파일에는 쓰지 않음).
//   빛       장의 Light 그대로 + 툴이 거는 엷은 반구 환경광(값은 툴 안에 고정, 빛 없는 장도 모양이 보이게).
// 패스는 RGBA8(뷰포트 성분이 그림으로 씀) + 깊이 D32, LitPipeline TONEMAPPED.

#include <cstdint>
#include <memory>

#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_stage.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_scene.h"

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
        PassGraph* resize(uint32_t width, uint32_t height, std::unique_ptr<PassGraph>* old);
        PassGraph* node() const noexcept { return node_.get(); }

        /// 그리기 전 매 프레임: 카메라를 고르고(장의 첫 Camera, 없으면 기본) 머티리얼 없는 항목에 기본 머티리얼을 겁니다.
        /// 장의 카메라를 쓰면 true.
        bool frame(const Stage& stage);

    private:
        Scene3D<> scene_;
        View3D view_;
        LitPipeline lit_;
        LitMaterial gray_;
        Transform3D<> fallback_;
        std::unique_ptr<PassGraph> node_;
        /// 지금 보기 카메라가 붙은 장 카메라의 Transform(없으면 기본).
        const void* attached_ = nullptr;
    };
}

#endif // YR_TOOL_VIEW_H_
