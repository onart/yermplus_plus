#ifndef YR_TOOL_CAMERA_H_
#define YR_TOOL_CAMERA_H_

// 툴 카메라(spec-17 T3 P1): 뷰포트의 기본 보기. 셈만 들고(GPU·창 없음) 보기의 말단 Transform 에 놓습니다(apply).
//   상태     위치·회전(요·피치, 라디안 — 롤 없음)·궤도 중심·거리·날기 속도. 늘 위치 = 중심 − 앞 × 거리 를 지킵니다.
//   궤도     Alt + 왼쪽 끌기: 중심 둘레로 돌림(orbit). Alt + 가운데: 화면 이동(pan — 중심도 함께). Alt + 오른쪽·휠: 거리(dolly).
//   날기     오른쪽을 누른 채: 마우스로 고개(look — 위치 그대로, 중심이 따라감), WASD·QE 로 움직임(fly), 휠 = 날기 속도(flySpeed).
//   맞추기   F: 상자(선택의 AABB, 없으면 장 전체)가 시야에 들도록 중심·거리(frame).
// 좌표는 엔진 규약(왼손, Y 위, 카메라 앞 +Z). 요가 양수면 앞이 +X 로, 피치가 양수면 고개를 숙입니다(quat::fromEuler 그대로).
//
// 툴 2D 카메라(spec-53 J2D-5, ToolCamera2D): 2D 보기를 켰을 때의 2D 보기 카메라. 장을 고치지 않습니다(장의 Camera2D 는 그대로).
//   상태     position = 화면 왼쪽 위에 오는 월드 점, zoom = 월드 한 단위의 화면 픽셀 수(회전 없음 — 월드 y 아래, 화면과 같은 방향).
//   조작     가운데 끌기·Alt + 왼쪽 끌기: 화면 이동(pan — 장면이 커서를 따라옴). 휠: 커서 아래 점을 고정한 채 확대(zoomAt).
//            F: 상자(선택의 경계, 없으면 장 전체)가 화면에 들게(frame).
//   놓기     apply 가 View2D 카메라 말단에 위치 position·크기 1/zoom 을 놓습니다(뷰 행렬 = 그 역 → 픽셀 = (월드 − position) × zoom).

#include "../../src/core/yr_transform.h"
#include "../../src/math/yr_math.h"
#include "../../src/math/yr_volume.h"

namespace yr::tool {

    class ToolCamera {
    public:
        struct State {
            vec3 position{ 0, 3, 6 };
            /// x = 요, y = 피치(라디안).
            vec2 rotation{ 3.14159265f, 0.46364761f };
            vec3 pivot{ 0, 0, 0 };
            float distance = 6.70820393f;
            /// 날기 속도(월드 단위 / 초).
            float flySpeed = 5.0f;
        };
        /// 피치 한계(±89°).
        static constexpr float PITCH_LIMIT = 1.55334303f;
        static constexpr float MIN_DISTANCE = 0.01f, MAX_DISTANCE = 100000.0f;
        static constexpr float MIN_FLY_SPEED = 0.01f, MAX_FLY_SPEED = 10000.0f;
        /// 끌기 한 픽셀의 돌림(라디안).
        static constexpr float ORBIT_PER_PIXEL = 0.006f;

        const State& state() const noexcept { return state_; }
        /// 상태를 받습니다. 유한하지 않거나 범위 밖 칸은 고쳐(거리·속도는 한계로, 피치는 자름) 위치를 다시 셉니다. 고친 칸이 있으면 false.
        bool setState(const State& s);
        /// 기본 상태((0, 3, 6) 에서 원점 — T2 의 기본 카메라와 같음).
        void reset() { state_ = State(); }

        quat rotation() const;
        vec3 forward() const;
        vec3 right() const;
        vec3 up() const;

        /// 픽셀 끌기만큼 궤도를 돕니다(dx 오른쪽 +, dy 아래 +).
        void orbit(float dx, float dy);
        /// 화면 이동: 픽셀 끌기 × worldPerPixel(궤도 중심 깊이에서 한 픽셀의 월드 길이)만큼 장면이 커서를 따라오게.
        void pan(float dx, float dy, float worldPerPixel);
        /// 거리를 steps 눈금만큼(양수 = 다가감, 눈금 하나 15%).
        void dolly(float steps);
        /// 날기의 고개 돌림(위치 그대로).
        void look(float dx, float dy);
        /// 날기: move 는 카메라 축(x 오른쪽, y 위, z 앞)의 방향(길이 무관 — 0 이 아니면 정규화), seconds 동안 flySpeed 로.
        void fly(const vec3& move, float seconds);
        /// 날기 속도를 steps 눈금만큼(양수 = 빠르게, 눈금 하나 20%).
        void changeFlySpeed(float steps);
        /// 상자가 세로 시야 fovY·비율 aspect 에 들게 중심·거리를 맞춥니다(방향 그대로). 빈 상자는 아무것도 안 하고 false.
        bool frame(const AABB3D& box, float fovY, float aspect);
        /// 중심 깊이에서 한 픽셀의 월드 길이(세로 시야 fovY, 뷰포트 높이 heightPixels).
        float worldPerPixel(float fovY, float heightPixels) const;

        /// 말단에 위치·회전을 놓습니다(크기 1).
        void apply(Transform3D<>* t) const;

    private:
        State state_;
    };

    class ToolCamera2D {
    public:
        struct State {
            vec2 position{ 0, 0 };
            float zoom = 1.0f;
        };
        static constexpr float MIN_ZOOM = 1.0f / 64.0f, MAX_ZOOM = 64.0f;

        const State& state() const noexcept { return state_; }
        /// 상태를 받습니다. 유한하지 않은 위치는 기본으로, 확대는 한계로 고칩니다. 고친 칸이 있으면 false.
        bool setState(const State& s);
        void reset() { state_ = State(); }

        /// 픽셀 끌기만큼 화면 이동(dx 오른쪽 +, dy 아래 +).
        void pan(float dx, float dy);
        /// 확대를 steps 눈금만큼(양수 = 가까이, 눈금 하나 15%), 픽셀 pixel 아래의 월드 점은 그 자리에.
        void zoomAt(float steps, const vec2& pixel);
        /// 월드 상자 lo–hi 가 화면(viewport 픽셀)에 여백 10% 로 들게. 빈 상자(넓이·높이 둘 다 0 이면 그 점을 가운데로)·유한하지 않으면 false.
        bool frame(const vec2& lo, const vec2& hi, const vec2& viewport);
        vec2 toWorld(const vec2& pixel) const { return vec2(state_.position.x + pixel.x / state_.zoom, state_.position.y + pixel.y / state_.zoom); }
        vec2 toPixel(const vec2& world) const { return vec2((world.x - state_.position.x) * state_.zoom, (world.y - state_.position.y) * state_.zoom); }

        /// 말단에 위치·크기를 놓습니다(회전 없음).
        void apply(Transform2D<>* t) const;

    private:
        State state_;
    };
}

#endif // YR_TOOL_CAMERA_H_
