#ifndef YR_TOOL_GIZMO2D_H_
#define YR_TOOL_GIZMO2D_H_

// 2D 보기의 기즈모 셈과 고르기(spec-53 J2D-5). 3D 기즈모(yr_tool_gizmo.h)와 같은 꼴·공간·중심·스냅을 쓰고, 그리기는 ViewOverlay 입니다
// (툴이 화면 픽셀 공간 모양을 쌓음). 여기는 자리·고르기·끌기만 듭니다(GPU 없음).
//   좌표    월드는 2D 장의 좌표(y 아래), 화면은 뷰포트 픽셀(왼쪽 위 원점). GizmoView2D 가 둘 사이의 아핀 변환을 듭니다.
//   크기    손잡이는 화면에서 일정(SIZE_PIXELS). 고르기는 픽셀 거리로 합니다.
//   손잡이  옮기기: X·Y 화살표, 사분면 네모(CENTER — 자유 이동), 원점의 피벗 점(PIVOT — 툴이 pivotHandle 을 켤 때만).
//           돌리기: 고리(RING), 피벗 점. 크기: X·Y 선 끝 상자, 원점 상자(CENTER — 고르게). 몸 끌기(BODY)는 툴이 고르기로 정합니다.
//   끌기    한 번 끌기 = 명령 하나(툴이 놓을 때 묶음). 결과는 시작부터의 변화(Gizmo2DDelta):
//             옮기기  월드 이동(축 = 축 방향 성분, CENTER·BODY = 그대로). 스냅은 축(가운데는 기즈모 두 축)마다 move 의 배수.
//             돌리기  각(라디안, Transform2D 의 회전 방향 — y 아래 월드에서 화면 시계 방향이 +). 쌓아 반 바퀴를 넘어도 됨. 스냅은 rotate°.
//             크기    축 = 시작 거리에 대한 비, CENTER = 화면 오른쪽으로 끈 픽셀 / SIZE_PIXELS + 1(두 축 같게). 스냅은 1 + scale 의 배수.
//             피벗    새 원점(월드). 스냅이면 move 의 배수 격자. 부품 pivot 과 위치는 툴이 고칩니다(그림은 제자리).
//   적용    apply 가 노드마다 시작 지역 값과 부모 전역 행렬로 새 지역 값을 셉니다(이동은 부모 공간으로, 회전은 부모가 뒤집혔으면 반대로,
//           크기는 지역 축마다 곱 — 3D 와 같음).
//   고르기  2D 노드의 그리기 항목(RenderItem2D — 부품 스프라이트·도형·글자 페이지·타일맵 청크 …)의 지역 경계(AABB·원)를 그 출처 전역
//           행렬로 옮겨 맞힙니다(투명 픽셀도 맞음). 겹치면 앞에 그려진 것(정렬 우선순위가 크고, 같으면 축 정렬 값 + 치우침이 작은 것 —
//           View2D 의 AXIS (0, −1) 와 BACK_TO_FRONT 차례).

#include <cstdint>
#include "../../src/core/yr_array.h"

#include "../../src/math/yr_math.h"
#include "yr_tool_gizmo.h"

namespace yr {
    class Entity;
    class RenderItem2DBase;
}

namespace yr::tool {

    /// 2D 아핀 변환(점 p → x × p.x + y × p.y + t).
    struct Affine2D {
        vec2 x{ 1, 0 };
        vec2 y{ 0, 1 };
        vec2 t{ 0, 0 };

        /// cmat3(열 간격 4) 에서.
        static Affine2D from(const cmat3& m);
        vec2 point(const vec2& p) const { return vec2(x.x * p.x + y.x * p.y + t.x, x.y * p.x + y.y * p.y + t.y); }
        vec2 vector(const vec2& v) const { return vec2(x.x * v.x + y.x * v.y, x.y * v.x + y.y * v.y); }
        float det() const { return x.x * y.y - y.x * x.y; }
        /// 역. 뒤집을 수 없으면 false(out 은 항등).
        bool inverse(Affine2D* out) const;
        Affine2D operator*(const Affine2D& o) const;
    };

    /// 기즈모를 보는 2D 보기(뷰포트 하나).
    struct GizmoView2D {
        /// 월드 → 픽셀, 픽셀 → 월드.
        Affine2D toPixel;
        Affine2D toWorld;
        vec2 viewport{ 1, 1 };

        /// 둘을 함께 놓습니다(뒤집을 수 없으면 false).
        bool set(const Affine2D& worldToPixel, const vec2& viewportPixels);
        /// 한 픽셀의 월드 길이(가로).
        float worldPerPixel() const;
    };

    enum class Gizmo2DHandle : uint8_t { NONE, X, Y, CENTER, RING, BODY, PIVOT };

    struct Gizmo2DDelta {
        vec2 move{ 0, 0 };
        float rotate = 0.0f;
        vec2 scale{ 1, 1 };
        /// PIVOT 끌기의 새 원점(월드).
        vec2 pivotTo{ 0, 0 };
    };

    class Gizmo2D {
    public:
        /// 한 단위(화살표 길이·고리 반지름)의 화면 픽셀 수.
        static constexpr float SIZE_PIXELS = 90.0f;
        /// 손잡이를 맞히는 픽셀 거리.
        static constexpr float HIT_PIXELS = 6.0f;

        GizmoMode mode = GizmoMode::MOVE;
        GizmoSpace space = GizmoSpace::WORLD;
        GizmoPivot pivot = GizmoPivot::LAST;
        /// 피벗 점을 둘지(툴: primary 에 pivot 칸이 듣는 부품이 있고 중심이 LAST 일 때, 옮기기·돌리기에서).
        bool pivotHandle = false;
        Gizmo2DHandle hover = Gizmo2DHandle::NONE;

        /// 중심(월드)과 축 각(라디안 — 월드면 0).
        void place(const vec2& origin, float angle);
        const vec2& origin() const noexcept { return origin_; }
        float angle() const noexcept { return angle_; }
        /// 축 i(0~1)의 월드 방향(단위).
        vec2 axis(int i) const;
        /// 축 i 의 화면 방향(단위, 월드 축을 픽셀로 옮겨 정규화).
        vec2 screenAxis(const GizmoView2D& view, int i) const;

        /// 픽셀이 맞은 손잡이(지금 꼴의 것만, BODY 는 아님). 없으면 NONE.
        Gizmo2DHandle hit(const GizmoView2D& view, const vec2& pixel) const;
        /// handle 로 끌기를 시작합니다(NONE 이면 false). BODY 는 CENTER 와 같은 자유 이동입니다(꼴과 무관).
        bool beginDrag(Gizmo2DHandle handle, const GizmoView2D& view, const vec2& pixel);
        /// 시작부터의 변화. snap 이 nullptr 이면 스냅 없음.
        Gizmo2DDelta drag(const GizmoView2D& view, const vec2& pixel, const GizmoSnap* snap);
        void endDrag() noexcept { active_ = Gizmo2DHandle::NONE; }
        bool dragging() const noexcept { return active_ != Gizmo2DHandle::NONE; }
        Gizmo2DHandle active() const noexcept { return active_; }

        /// 노드의 지역 값(Transform2D 칸).
        struct Local {
            vec2 position{ 0, 0 };
            float rotation = 0.0f;
            vec2 scale{ 1, 1 };
        };
        /// 시작 지역 값 start 에 변화 d(PIVOT 은 빼고)를 줍니다. parentGlobal 은 부모의 전역(없으면 항등).
        static Local apply(const Local& start, const Affine2D& parentGlobal, const Gizmo2DDelta& d);

    private:
        vec2 origin_{ 0, 0 };
        float angle_ = 0.0f;
        // ---- 끌기 상태(시작 때 굳힘) ----
        Gizmo2DHandle active_ = Gizmo2DHandle::NONE;
        GizmoMode dragMode_ = GizmoMode::MOVE;
        vec2 dragOrigin_{ 0, 0 };
        vec2 dragAxes_[2];
        vec2 dragStart_{ 0, 0 };
        vec2 dragStartPixel_{ 0, 0 };
        vec2 dragLast_{ 0, 0 };
        float dragAngle_ = 0.0f;
        /// 시작 때 한 단위의 월드 길이.
        float dragUnit_ = 1.0f;
        Gizmo2DDelta last_;
    };

    /// 2D 노드의 그리기 항목과 그 출처 전역.
    struct Item2D {
        const RenderItem2DBase* item = nullptr;
        Affine2D global;
    };
    /// 노드의 그리기 부품 항목을 모읍니다(part 가 비면 모든 부품, 아니면 그 이름의 부품만 — "Sprite"·"Shape" …). 더한 수.
    uint32_t nodeItems2D(const Entity& e, const char* part, Array<Item2D>* out);
    /// 노드에 Transform2D 가 있으면 그 전역(out), 없으면 false.
    bool nodeGlobal2D(const Entity& e, Affine2D* out);
    /// 항목의 월드 네 모서리(AABB 는 지역 사각, 원은 그 바깥 사각). 빈 경계면 false.
    bool itemCorners2D(const Item2D& it, vec2 out[4]);
    /// 월드 점 p 가 항목 경계 안인지.
    bool itemContains2D(const Item2D& it, const vec2& p);
    /// 앞뒤 견줌 값: 우선순위(클수록 앞), 그다음 key(작을수록 앞) — View2D AXIS (0, −1) 의 BACK_TO_FRONT.
    void itemOrder2D(const Item2D& it, int32_t* priority, float* key);
}

#endif // YR_TOOL_GIZMO2D_H_
