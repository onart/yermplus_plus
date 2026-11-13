#ifndef YR_TOOL_GIZMO_H_
#define YR_TOOL_GIZMO_H_

// 뷰포트 기즈모의 셈(spec-17 T3 P4·P5). 그리기는 ViewOverlay(yr_tool_overlay.h)이고 여기는 자리·고르기·끌기만 듭니다(GPU 없음).
//   꼴      옮기기(W)·돌리기(E)·크기(R). 축은 월드(GizmoSpace::WORLD) 또는 primary 노드의 전역 회전(LOCAL, X 로 바꿈).
//   중심    primary(마지막에 고른 것, GizmoPivot::LAST) 또는 고른 것들의 경계 중심(CENTER). 툴이 place 로 줍니다.
//   크기    화면에서 일정(SIZE_PIXELS — 한 단위 = 중심 깊이에서 그 픽셀 수의 월드 길이). 깊이 시험 없이 맨 위에 그립니다.
//   고르기  CPU 해석 도형과 광선(누른 픽셀의 월드 광선): 축 = 캡슐, 평면 = 사각형, 회전 = 고리(앞쪽 반만), 크기 = 축 끝 공, 가운데 = 공
//           (옮기기는 화면 평면 자유 이동, 크기는 고르게). 돌리기의 화면 고리(SCREEN)는 카메라를 마주보는 큰 고리입니다.
//           여럿 맞으면 광선에서 가까운 것(가운데가 맞으면 가운데).
//   끌기    한 번 끌기 = 명령 하나(툴이 놓을 때 묶어 쌓음 — T2 P4). 결과는 시작부터의 변화(GizmoDelta)입니다:
//             옮기기  월드 이동(축 = 축 위 가장 가까운 점, 평면 = 그 평면과 광선의 만남, 가운데 = 시작 점을 지나 카메라를 마주보는 평면).
//             돌리기  월드 회전(축 둘레 — 그 축의 평면과 광선이 만나는 점의 각, 쌓아 반 바퀴를 넘어도 됨).
//             크기    기즈모 축마다 배율(축 = 시작 거리에 대한 비, 가운데 = 화면 오른쪽으로 끈 길이 / 기즈모 크기 + 1, 세 축 같게).
//           스냅(Ctrl 을 누른 채, GizmoSnap): 이동은 축(평면은 두 축, 가운데는 월드 세 축)마다 move 의 배수, 회전 각은 rotate°의 배수,
//           배율은 1 + scale 의 배수.
//   적용    apply 가 노드마다 시작 지역 값(위치·회전·크기)과 부모 전역 행렬로 새 지역 값을 셉니다. 여럿 고르면 각자에 같은 상대 변화
//           (이동·회전은 각자 자리에서, 크기는 각자 지역 축에) — P4.

#include <cstdint>

#include "../../src/math/yr_math.h"
#include "../../src/math/yr_volume.h"

namespace yr::tool {

    enum class GizmoMode : uint8_t { MOVE, ROTATE, SCALE };
    enum class GizmoSpace : uint8_t { WORLD, LOCAL };
    enum class GizmoPivot : uint8_t { LAST, CENTER };
    /// 손잡이. X·Y·Z = 축(옮기기·크기) 또는 그 축 둘레 고리(돌리기), XY·YZ·ZX = 평면(옮기기), SCREEN = 화면 고리(돌리기),
    /// CENTER = 가운데(옮기기는 화면 평면, 크기는 고르게).
    enum class GizmoHandle : uint8_t { NONE, X, Y, Z, XY, YZ, ZX, SCREEN, CENTER };

    struct GizmoSnap {
        float move = 0.5f;
        /// 도.
        float rotate = 15.0f;
        float scale = 0.1f;
    };

    /// 기즈모를 보는 카메라(뷰포트 하나). 행렬은 STANDARD 클립 규약(CPU 셈 — 백엔드와 무관).
    struct GizmoView {
        vec3 eye{ 0, 0, 0 };
        /// 앞·오른쪽(단위).
        vec3 forward{ 0, 0, 1 };
        vec3 right{ 1, 0, 0 };
        cmat4 viewProj;
        cmat4 invViewProj;
        /// 뷰포트 픽셀 크기.
        vec2 viewport{ 1, 1 };
        bool perspective = true;
        float fovY = 1.04719755f;
        /// 직교일 때 세로 높이(월드).
        float orthoHeight = 10.0f;

        /// 점 p 의 깊이에서 한 픽셀의 월드 길이.
        float worldPerPixel(const vec3& p) const;
        /// 픽셀(왼쪽 위 원점, 픽셀 중심은 +0.5)의 월드 광선. 실패면 false.
        bool ray(const vec2& pixel, Ray3D* out) const;
    };

    struct GizmoDelta {
        vec3 move{ 0, 0, 0 };
        quat rotate;
        vec3 scale{ 1, 1, 1 };
    };

    class Gizmo {
    public:
        /// 한 단위의 화면 픽셀 수.
        static constexpr float SIZE_PIXELS = 90.0f;

        GizmoMode mode = GizmoMode::MOVE;
        GizmoSpace space = GizmoSpace::WORLD;
        GizmoPivot pivot = GizmoPivot::LAST;
        /// 포인터가 올라간 손잡이(그리기 강조, 툴이 hit 결과로 둠).
        GizmoHandle hover = GizmoHandle::NONE;

        /// 중심과 축(축 회전 — 월드면 무회전). 끄는 동안에는 시작 값 그대로 그려도 되게 툴이 끝날 때까지 다시 주지 않아도 됩니다.
        void place(const vec3& origin, const quat& axes);
        const vec3& origin() const noexcept { return origin_; }
        const quat& axes() const noexcept { return axes_; }
        /// 축 i(0~2)의 월드 방향.
        vec3 axis(int i) const;
        /// 한 단위의 월드 길이(화면 크기 일정).
        float unit(const GizmoView& view) const;

        /// 광선이 맞은 손잡이(지금 꼴의 것만). 없으면 NONE.
        GizmoHandle hit(const GizmoView& view, const Ray3D& ray) const;
        /// handle 로 끌기를 시작합니다(NONE 이거나 광선이 그 손잡이의 끌기 면을 못 만나면 false).
        bool beginDrag(GizmoHandle handle, const GizmoView& view, const Ray3D& ray);
        /// 시작부터의 변화. snap 이 nullptr 이면 스냅 없음. 광선이 끌기 면과 나란하면 지난 값.
        GizmoDelta drag(const GizmoView& view, const Ray3D& ray, const GizmoSnap* snap);
        void endDrag() noexcept { active_ = GizmoHandle::NONE; }
        bool dragging() const noexcept { return active_ != GizmoHandle::NONE; }
        GizmoHandle active() const noexcept { return active_; }

        /// 노드의 지역 값.
        struct Local {
            vec3 position{ 0, 0, 0 };
            quat rotation;
            vec3 scale{ 1, 1, 1 };
        };
        /// 시작 지역 값 start 에 변화 d 를 줍니다. parentGlobal 은 부모의 전역 행렬(부모가 없으면 단위)이고, 이동·회전은 월드 값을 부모
        /// 공간으로 옮겨 넣습니다(부모의 전단은 회전에서 무시). 크기는 지역 축마다 곱합니다.
        static Local apply(const Local& start, const cmat4& parentGlobal, const GizmoDelta& d);

    private:
        vec3 origin_{ 0, 0, 0 };
        quat axes_;
        // ---- 끌기 상태(시작 때 굳힘) ----
        GizmoHandle active_ = GizmoHandle::NONE;
        vec3 dragOrigin_{ 0, 0, 0 };
        vec3 dragAxes_[3];
        /// 끌기 면의 법선(평면·가운데·회전) 또는 축(축 끌기).
        vec3 dragNormal_{ 0, 0, 1 };
        /// 시작 점(평면 끌기), 시작 축 매개변수(축 끌기), 회전의 지난 방향.
        vec3 dragStart_{ 0, 0, 0 };
        float dragParam_ = 0.0f;
        vec3 dragLast_{ 0, 0, 0 };
        float dragAngle_ = 0.0f;
        /// 시작 때의 한 단위.
        float dragUnit_ = 1.0f;
        vec3 dragRight_{ 1, 0, 0 };
        GizmoDelta last_;
    };
}

#endif // YR_TOOL_GIZMO_H_
