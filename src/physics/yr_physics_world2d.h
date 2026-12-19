#ifndef YR_PHYSICS_WORLD2D_H_
#define YR_PHYSICS_WORLD2D_H_

// 2D 물리 맥락(spec-52 PH, Box2D v3.2.0 — externals/box2d). 최상위 옵션 YERM_PHYSICS2D(코드 정의 YR_PHYSICS2D).
//
// 단위: 월드 단위 = 픽셀(2D 씬 좌표 그대로, y 아래). Box2D 의 길이 단위(픽셀/미터)를 b2SetLengthUnitsPerMeter 로 맞춰
//   0.1~10 m 에 맞춘 Box2D 의 문턱들이 픽셀 세계에서도 같은 크기로 돕니다. 우리 층에서 단위를 바꾸지 않으므로
//   Box2D 핸들을 직접 쓸 때(yr_physics_world2d_box2d.h)도 같은 단위입니다. 속도 px/s, 밀도 px² 당.
// 이 헤더는 Box2D 헤더를 넣지 않습니다. Box2D API 를 직접 부를 곳만 yr_physics_world2d_box2d.h 를 넣습니다.

namespace yr {

    class PhysicsWorld2D {
    public:
        /// Box2D 길이 단위(픽셀/미터)를 정합니다. 프로세스 전역 값이라 첫 월드를 만들기 전에만 받고(true),
        /// 그 뒤나 0 이하·유한하지 않은 값은 경고를 남기고 무시합니다(false). 부르지 않으면 32.
        static bool setPixelsPerMeter(float pixelsPerMeter);
        /// 정해 둔(첫 월드 뒤에는 쓰이고 있는) 길이 단위.
        static float pixelsPerMeter();
    private:
        /// 첫 월드를 만들 때 한 번: 길이 단위를 Box2D 에 넘기고 그 뒤 바꾸지 못하게 잠급니다.
        static void applyLengthUnits();
    };

}

#endif
