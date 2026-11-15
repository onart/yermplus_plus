#ifndef YR_TOOL_OVERLAY_H_
#define YR_TOOL_OVERLAY_H_

// 뷰포트 겹그리기(spec-17 T3 P4·P6·P7): 게임 렌더러(S)가 그린 뒤 툴 그리기를 별도 패스로 얹습니다(축 5).
//   패스    주 패스의 색 0 을 빌려(shareFrom) LOAD 하고 깊이 타깃은 두지 않습니다. 장 깊이는 주 패스의 깊이 타깃(sampledAfter)을
//           텍스처로 읽습니다(격자·윤곽). 노드는 주 노드를 선행으로 둡니다(같은 이미지 — 순서는 선행이 정함).
//   차례    격자 → 선택 윤곽 → 아이콘 → 기즈모. 모두 알파 섞기, 깊이 시험은 격자만(셰이더가 장 깊이와 견줌).
//   격자    XZ 평면(y = 0) 큰 사각형(가운데·반 너비·칸 크기는 툴이 frame 에 줌), 멀어지면 흐림(tool_grid.frag).
//   윤곽    윤곽 IdPass 의 가림·깊이와 장 깊이로 가장자리(tool_outline.frag). 가림 패스가 없으면 그리지 않음.
//   선·면   툴이 frame().shapes 에 모양(OverlayMesh)·mvp·색·자르기 면·두께를 쌓습니다(아이콘·기즈모). 모양은 고정 메시(간격 STRIDE —
//           위치·다른 끝·옆)이고, 선은 세모로 펴서 정점 셰이더가 화면에서 두께(픽셀)만큼 벌립니다(선 래스터 규칙이 백엔드마다 달라 쓰지 않음).

#include <cstdint>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"

#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gfx_pass.h"
#include "../../src/math/yr_math.h"

namespace yr::tool {

    /// 겹그리기의 고정 모양(물체 공간).
    enum class OverlayMesh : uint8_t {
        /// 선: (0,0,0)–(0,0,1).
        LINE,
        /// 선 화살표: +Z 로 길이 1, 끝에 촉 넷.
        ARROW,
        /// 선 원: XY 평면 반지름 1(64 마디).
        CIRCLE,
        /// 면 사각형: XY 평면 [0, 1]²(평면 손잡이).
        SQUARE,
        /// 면 상자: [-1, 1]³(크기 손잡이).
        BOX,
        /// 면 사각형: XY 평면 [-1, 1]²(아이콘 고르기 판 — IdPass 에 줌).
        BILLBOARD,
        /// 선 카메라: 꼭짓점 원점에서 z = 1 의 사각형(±0.6, ±0.4)과 위 표시 세모.
        FRUSTUM,
        /// 선 원뿔: 꼭짓점 원점, z = 1 의 반지름 1 원과 옆선 넷.
        CONE,
        COUNT,
    };

    class ViewOverlay final : public PassRecorder {
    public:
        struct Shape {
            OverlayMesh mesh = OverlayMesh::LINE;
            /// 패스의 클립 규약으로 만든 투영 × 뷰 × 모델.
            cmat4 mvp;
            vec4 color{ 1, 1, 1, 1 };
            /// 물체 공간 자르기 면(n·p + d < 0 을 버림). 기본은 자르지 않음.
            vec4 clip{ 0, 0, 0, 1 };
            /// 선 두께(픽셀, 면 모양은 무시).
            float width = 2.0f;
        };
        /// 매 프레임 툴이 채우는 것.
        struct Frame {
            /// 패스의 클립 규약으로 만든 투영 × 뷰.
            cmat4 viewProj;
            vec3 eye{ 0, 0, 0 };
            bool grid = true;
            /// 격자 가운데(월드 x·z), 반 너비, 작은 칸 크기, 흐려져 사라지는 거리, 색(알파 = 세기).
            vec2 gridCenter{ 0, 0 };
            float gridExtent = 100.0f, gridCell = 1.0f, gridFade = 80.0f;
            vec4 gridColor{ 0.62f, 0.64f, 0.68f, 0.55f };
            bool outline = false;
            vec4 outlineColor{ 1.0f, 0.62f, 0.12f, 1.0f };
            /// 윤곽 두께(픽셀)·가려진 부분 알파 배.
            float outlineWidth = 2.0f, outlineHidden = 0.3f;
            Array<Shape> shapes;
        };

        ViewOverlay() = default;
        ViewOverlay(const ViewOverlay&) = delete;
        ViewOverlay& operator=(const ViewOverlay&) = delete;

        /// 셰이더·샘플러·고정 메시. 실패면 false.
        bool create();
        /// 주 패스(색 0 RGBA8 sampledAfter, 깊이 D32 sampledAfter)와 윤곽 가림 패스(빈 핸들이면 윤곽 없음)에 맞춰 새 패스 노드를 만듭니다
        /// (옛 노드는 old 로). 노드의 선행은 툴이 겁니다. 실패면 nullptr.
        PassGraph* resize(const RenderPass& main, const RenderPass& mask, UniquePtr<PassGraph>* old);
        PassGraph* node() const noexcept { return node_.get(); }
        Frame& frame() noexcept { return frame_; }
        /// 모양 메시의 정점 간격(위치 xyz·다른 끝 xyz·옆 — 위치 자리 0).
        static constexpr uint32_t STRIDE = 28;
        /// 모양 메시(IdPass 에 아이콘 판을 줄 때 등). 간격 STRIDE, 위치 자리 0.
        const Mesh& mesh(OverlayMesh m) const noexcept { return meshes_[size_t(m)]; }
        /// 모양이 선(세모로 펴서 두께를 줌)인가(아니면 면).
        static bool isLines(OverlayMesh m) noexcept;

        void record(RenderPass& pass) override;

    private:
        ShaderModule lineVertex_, lineFragment_, gridVertex_, gridFragment_, outlineVertex_, outlineFragment_;
        Sampler point_;
        Mesh meshes_[size_t(OverlayMesh::COUNT)];
        Mesh grid_;
        Pipeline faces_, gridPipeline_, outlinePipeline_;
        ShaderResourceSet gridSet_, outlineSet_;
        UniquePtr<PassGraph> node_;
        Frame frame_;
    };
}

#endif // YR_TOOL_OVERLAY_H_
