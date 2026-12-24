#ifndef YR_TOOL_VIEW_H_
#define YR_TOOL_VIEW_H_

// 뷰포트의 장 그리기(spec-17 T2 P8, T3). 게임 렌더러(S)를 그대로 쓰고 툴 그리기(격자·윤곽·아이콘·기즈모)는 ViewOverlay 입니다.
//   카메라   툴 카메라(T3 P1 — ToolCamera, 세로 시야 60°, near 0.1, 무한 far)가 기본. "장 카메라로 보기"면 장의 첫 Camera 부품(칸 번호 순),
//            없으면 고정 기본 카메라((0, 3, 6) 에서 원점 — T2 그대로). 고른 카메라는 lens() 로 읽습니다(고르기·기즈모 셈).
//   머티리얼 빌트인 등록의 형식은 엔진 LitMaterial 로 고정(게임 머티리얼 형식은 나중). 머티리얼이 없는 항목(기본 도형 등)은 툴의 회색
//            LitMaterial 로 보여 줍니다(툴만 — 장 파일에는 쓰지 않음).
//   빛       장의 Light 그대로 + 툴이 거는 엷은 반구 환경광(값은 툴 안에 고정, 빛 없는 장도 모양이 보이게).
// 패스는 RGBA8(뷰포트 성분이 그림으로 씀 — 겹그리기가 빌려 이어 그림) + 깊이 D32(저장·sampledAfter — 겹그리기가 읽음), LitPipeline TONEMAPPED.
// 2D(spec-53 J2D-3): 장의 2D 빌트인(StageScene2DContext)이 놓이는 Scene2D 를 둘째 패스가 3D 그림 위에 이어 그립니다(색을 빌려 LOAD,
//   SpritePipeline BACK_TO_FRONT). 카메라는 장의 첫 Camera2D(그 리그), 없으면 붙이지 않음(월드 원점이 화면 왼쪽 위, 1 단위 = 1 픽셀).
//   2D 보기(J2D-5)를 켜면 툴 2D 카메라(ToolCamera2D — 끌어 옮기기·확대, 장을 고치지 않음)로 봅니다.
// HL 조명(spec-53 J2D-4): LIT 2D 항목은 G 버퍼 노드(화면 + 여유 띠, SpritePipeline::gbuffer)에 그려지고 Lighting2D 가 화면 크기 조명 노드에
//   씁니다(빛 받는 것이 없는 픽셀은 알파 0). 섞기 노드가 그 결과를 3D 그림 위에 BLENDED 스프라이트 하나로 얹은 뒤 2D 노드가 이어 그립니다.
//   설정은 장의 첫 Lighting2D 부품(없으면 그 기본값 — 환경광 0·그림자 없음·여유 띠 0.125). 여유 띠가 바뀌면 조명 노드들을 새로 만듭니다.
//   2D 라이트 모듈을 끈 판(YERM_LIGHT2D OFF — 내보낸 게임의 export.modules)에는 조명 노드가 없고 2D 노드가 3D 노드 뒤에 바로 잇습니다.
//   사슬: 3D → G 버퍼 → 조명 → 섞기(3D 색 빌림) → 2D(3D 색 빌림) = last().

#include <cstdint>
#include "../../src/core/yr_unique_ptr.h"

#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_stage.h"
#include "../../src/core/yr_array.h"
#include "../../src/scene/yr_light2d.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_scene.h"
#include "../../src/scene/yr_sprite.h"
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
        /// 2D 씬과 그 머티리얼 파이프라인(장의 2D 맥락이 씀).
        Scene2D<>& scene2d() noexcept { return scene2d_; }
        const SpritePipeline& sprite() const noexcept { return sprite_; }

        /// 뷰포트 픽셀 크기로 패스 노드(3D)와 2D 노드(3D 노드의 색을 빌려 이어 그림, 선행 = 3D 노드)를 새로 만듭니다. 옛 노드들은 이
        /// 부름 뒤에 놓으십시오(old·old2d 로 넘김 — 선행으로 건 쪽이 새 노드로 바꾼 다음). 실패면 nullptr(3D 노드를 돌려줌).
        /// 뒤 노드(겹그리기·화면)는 last() 를 선행으로 거십시오.
        PassGraph* resize(uint32_t width, uint32_t height, UniquePtr<PassGraph>* old, UniquePtr<PassGraph>* old2d);
        PassGraph* node() const noexcept { return node_.get(); }
        /// 장 그림이 끝나는 노드(2D 노드).
        PassGraph* last() const noexcept { return node2d_.get(); }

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
        /// 장의 첫 Camera(없으면 기본). 장의 카메라를 쓰면 true. 2D 는 tool2d 가 있으면 툴 2D 카메라, 없으면 장의 첫 Camera2D(없으면 원점 고정).
        bool frame(const Stage& stage, const ToolCamera* tool, const ToolCamera2D* tool2d = nullptr);
        /// 지난 frame 에 2D 보기가 붙은 장 Camera2D 리그의 전역 행렬(픽셀 = 그 역 × 월드). 툴 2D 카메라이거나 원점 고정이면 false.
        bool stageCamera2D(cmat3* out) const;
        const Lens& lens() const noexcept { return lens_; }

    private:
#if defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        /// 조명 노드 셋(G 버퍼·조명·섞기)을 지금 크기·여유 띠로 새로 만들고 잇습니다(옛것은 retired_ 로). pass3d 는 3D 노드의 패스.
        bool buildLit(const RenderPass& pass3d);
#endif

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
        SpritePipeline sprite_;
        Scene2D<> scene2d_;
        View2D view2d_;
        UniquePtr<PassGraph> node2d_;
        /// 2D 보기 카메라가 붙은 리그(툴 2D 카메라면 &toolTransform2D_, 없으면 nullptr — 원점 고정).
        const void* attached2d_ = nullptr;
        /// 툴 2D 카메라의 말단.
        Transform2D<> toolTransform2D_;

        // ---- HL 조명(J2D-4)
        UniquePtr<PassGraph> gbuffer_;
        UniquePtr<PassGraph> lit2d_;
        UniquePtr<PassGraph> comp_;
        Scene2D<> compScene_;
        View2D compView_;
        SpriteMaterial compMaterial_;
        SpriteBatch compBatch_;
        RenderItem2D<> compItem_;
        bool compRegistered_ = false;
        /// 조명 노드의 색(섞기 머티리얼이 읽음).
        Texture litTexture_;
        uint32_t width_ = 0, height_ = 0;
        /// 바꾼 조명 노드(몇 프레임 뒤에 놓음 — 앞 프레임이 아직 쓸 수 있음).
        struct Retired {
            uint32_t at = 0;
            UniquePtr<PassGraph> node;
        };
        Array<Retired> retired_;
        uint32_t ticks_ = 0;
#if defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        /// 노드보다 먼저 소멸(타깃 노드의 기록 콜백을 비움).
        Lighting2D lighting_;
#endif
    };
}

#endif // YR_TOOL_VIEW_H_
