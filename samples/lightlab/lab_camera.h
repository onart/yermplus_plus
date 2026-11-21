#ifndef LAB_CAMERA_H_
#define LAB_CAMERA_H_

// 실험장 카메라(spec-27 축 4): 툴 카메라(tool/ouroboros/yr_tool_camera)와 같은 꼴을 앱 층에 새로 둔 것(툴 코드를 가져다 쓰지 않음).
// 셈만 들고(GPU·창·입력 없음) 보기의 말단 Transform 에 놓습니다(apply). 입력을 이 셈으로 바꾸는 것은 앱(lab_app.cpp)입니다.
//   상태     위치·회전(요·피치, 라디안 — 롤 없음)·궤도 중심·거리·날기 속도. 늘 위치 = 중심 − 앞 × 거리 를 지킵니다.
//   궤도     orbit(중심 둘레로 돌림)·pan(화면 이동 — 중심도 함께)·dolly(거리).
//   날기     look(위치 그대로, 중심이 따라감)·fly(카메라 축으로 움직임)·changeFlySpeed.
//   처음 자리 setHome 으로 둔 상태로 reset 이 되돌립니다(R 키·UI 트리거).
// 좌표는 엔진 규약(왼손, Y 위, 카메라 앞 +Z). 요가 양수면 앞이 +X 로, 피치가 양수면 고개를 숙입니다(quat::fromEuler 그대로).

#include "../../src/core/yr_transform.h"
#include "../../src/math/yr_math.h"

namespace yr::lab {

    class LabCamera {
    public:
        struct State {
            vec3 position{ 0, 3, -6 };
            /// x = 요, y = 피치(라디안).
            vec2 rotation{ 0.0f, 0.46364761f };
            vec3 pivot{ 0, 0, 0 };
            float distance = 6.70820393f;
            /// 날기 속도(월드 단위 / 초).
            float flySpeed = 4.0f;
        };
        /// 피치 한계(±89°).
        static constexpr float PITCH_LIMIT = 1.55334303f;
        static constexpr float MIN_DISTANCE = 0.05f, MAX_DISTANCE = 10000.0f;
        static constexpr float MIN_FLY_SPEED = 0.05f, MAX_FLY_SPEED = 50.0f;
        /// 끌기 한 픽셀의 돌림(라디안).
        static constexpr float ORBIT_PER_PIXEL = 0.006f;

        const State& state() const noexcept { return state_; }
        /// 위치·회전(쿼터니언, 롤은 버림)·궤도 거리로 처음 자리를 두고 그 자리로 갑니다. 날기 속도는 그대로 둡니다.
        void setHome(const vec3& position, const quat& rotation, float distance);
        /// 처음 자리로(날기 속도는 그대로).
        void reset();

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
        /// 날기: move 는 카메라 축(x 오른쪽, y 위, z 앞)의 방향(길이 1 이하 — 넘으면 정규화, 가상 막대는 1 보다 작게 줌), seconds 동안 flySpeed 로.
        void fly(const vec3& move, float seconds);
        /// 날기 속도를 steps 눈금만큼(양수 = 빠르게, 눈금 하나 20%).
        void changeFlySpeed(float steps);
        /// 날기 속도를 바로 둡니다(Debug Parameter 손잡이). 범위 밖은 자릅니다.
        void setFlySpeed(float speed);
        /// 중심 깊이에서 한 픽셀의 월드 길이(세로 시야 fovY, 뷰포트 높이 heightPixels).
        float worldPerPixel(float fovY, float heightPixels) const;

        /// 말단에 위치·회전을 놓습니다(크기 1).
        void apply(Transform3D<>* t) const;

    private:
        State state_;
        State home_;
    };
}

#endif // LAB_CAMERA_H_
