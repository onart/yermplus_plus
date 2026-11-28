#ifndef YR_CAMERA_RIG2D_H_
#define YR_CAMERA_RIG2D_H_

// 2D 카메라 보조(spec-31 OS1e): 따라가기·데드존·부드럽게 따라붙기·확대·경계 제한·흔들기·픽셀 맞춤. 들고 있는 Transform 을 tick 마다 써서
// View2D 의 카메라를 움직입니다(view.camera.attachTo(&rig.transform)). 그래픽스를 부르지 않습니다.
//
//   두 층  엔티티 없이(스택·힙) 쓰거나, 같은 타입을 컴포넌트로 Manager<CameraRig2D, 0, 0, Reap::MarkOnly>(Transform 을 주소로 이으므로
//          옮기지 않는 정책만). 컴포넌트면 Manager 가 프레임마다 update(dtNs) 를 부릅니다.
//   좌표   2D 씬과 같습니다(y 아래). 카메라는 화면 크기 viewSize(논리 픽셀, setViewSize)와 확대 zoom(1 = 월드 1 단위가 화면 픽셀 1)으로
//          월드의 가운데 center 를 화면 가운데에 둡니다. 화면 점 s 의 월드 점 = center + R(각) × (s − viewSize / 2) / zoom.
//          transform 의 자리는 화면 왼쪽 위의 월드 점, 회전은 흔들기 각, 균일 크기는 1 / zoom 입니다.
//   한 tick(update) 의 차례
//     1. 대상: follow(Transform) 의 전역 자리 또는 follow(점). 나중에 준 것이 이깁니다. 대상이 없으면 목표 그대로.
//     2. 데드존: 목표 가운데(goal)에서 화면 픽셀로 offset 만큼 비킨 자리를 가운데로 하는 반 크기 halfSize 상자(월드에서는 / zoom) 밖으로
//        대상이 나가면, 대상이 상자 가장자리에 오도록 goal 을 가장 적게 옮깁니다. 반 크기 0 이면 대상이 늘 그 자리에.
//     3. 부드럽게: center 와 zoom 을 goal 쪽으로 지수 감쇠 — 남은 차가 반감기(halfLife 초)마다 절반(zoom 은 로그에서). 0 이면 바로.
//        프레임을 쪼개도 결과가 같습니다(부동소수 오차 안).
//     4. 경계: 경계 사각형(월드)이 있으면 보이는 넓이(viewSize / zoom)가 밖을 보지 않게 goal·center 를 자릅니다(화면이 더 넓은 축은
//        경계 가운데). 그래서 카메라가 경계에 막혀 쌓아 둔 차가 없습니다.
//     5. 흔들기: 충격량 trauma(0~1, addShake 로 쌓고 초당 shakeDecay 씩 줄어듦)의 제곱 × 최대 자리(화면 픽셀)·최대 각만큼, 시드로 정해지는
//        매끄러운 1차원 값 잡음(시간은 ns 정수 누적, 빈도 Hz)으로 비킵니다. 경계 제한 뒤라 잠깐 경계 밖이 보일 수 있습니다.
//     6. 픽셀 맞춤(켜면): transform 에 쓸 왼쪽 위 자리를 화면 픽셀 격자(1 / zoom)에 반올림합니다. 안쪽 상태는 그대로(느린 이동이 멈추지 않음).
//   결정성 같은 입력·같은 dt 열이면 같은 결과입니다. 흔들기 모양은 시드와 누적 시간만으로 정해집니다.
//   스레드 tick 스레드 전용.
//
//   CameraRig2D rig;  rig.setViewSize(vec2(640, 360));  rig.follow(&player);  rig.setDeadZone(vec2(40, 24));  rig.setHalfLife(0.15f);
//   view.camera.attachTo(&rig.transform);
//   rig.update(dtNs);   // 매 tick(컴포넌트면 Manager 가)

#include "../core/yr_transform.h"
#include "../math/yr_volume.h"

#include <cstddef>
#include <cstdint>

namespace yr {
    class Entity;

    class CameraRig2D {
    public:
        /// 카메라 Transform. View2D::camera 를 여기에 붙이십시오. 직접 쓰지 마십시오(update 가 덮어씀).
        Transform2D<Affine::UNIFORM_SCALE_AFFINE> transform;

        CameraRig2D() = default;
        ~CameraRig2D() = default;
        CameraRig2D(const CameraRig2D&) = delete;
        CameraRig2D& operator=(const CameraRig2D&) = delete;

        /// 화면 크기(논리 픽셀, 양수 유한). 아니면 알린 뒤 그대로 둠. 기본 (640, 360).
        void setViewSize(const vec2& size);
        const vec2& getViewSize() const noexcept { return viewSize; }

        /// Transform 을 따라갑니다(tick 마다 전역 자리를 읽음, 대상이 먼저 소멸해도 안전 — 그때부터 대상 없음).
        template<Affine C>
        void follow(Transform<2, C>* target) {
            if (!target) { stopFollowing(); return; }
            targetTap.attachTo(target);
            followMode = FollowMode::TRANSFORM;
        }
        /// 점(월드)을 따라갑니다. 다시 부를 때까지 그 점.
        void follow(const vec2& point);
        /// 대상 없음(목표 그대로 머묾).
        void stopFollowing();

        /// 데드존: 화면 가운데에서 offset(화면 픽셀)만큼 비킨 자리를 가운데로 한 반 크기 halfSize(화면 픽셀, 0 이상). 기본 0·0.
        void setDeadZone(const vec2& halfSize, const vec2& offset = vec2(0, 0));
        /// 반감기(초, 0 이상 유한). 0 이면 바로 따라붙음. 기본 0.
        void setHalfLife(float seconds);
        float getHalfLife() const noexcept { return halfLife; }
        /// 확대 목표(양수 유한). instant 면 바로. 기본 1.
        void setZoom(float zoom, bool instant = false);
        /// 경계 사각형(월드, min < max). 빈 AABB2D 면 끔.
        void setBounds(const AABB2D& bounds);
        const AABB2D& getBounds() const noexcept { return bounds; }

        /// 흔들기 모양: 최대 자리(화면 픽셀, x·y), 최대 각(라디안), 빈도(Hz, 양수), 충격량 감소(초당, 0 이상), 시드. 기본 (12, 12)·0.05·15·1·0.
        void setShake(const vec2& maxOffset, float maxAngle, float frequency, float decayPerSecond, uint32_t seed);
        /// 충격량을 더합니다(1 에서 자름, 음수는 뺌).
        void addShake(float amount);
        float getTrauma() const noexcept { return trauma; }

        /// 픽셀 맞춤. 기본 끔.
        void setPixelSnap(bool on) noexcept { pixelSnap = on; }
        bool getPixelSnap() const noexcept { return pixelSnap; }

        /// 부드럽게 하지 않고 지금 대상(데드존 없이 가운데)·확대 목표로 바로 옮기고 transform 을 씁니다(장면 전환 때).
        void snap();
        /// dt(ns)만큼 진행하고 transform 을 씁니다(위 "한 tick").
        void update(uint64_t dtNs);
        /// Manager 가 프레임마다 부름.
        void update(size_t dtNs, const Entity&) { update(uint64_t(dtNs)); }

        /// 흔들기 전 가운데(월드).
        const vec2& getCenter() const noexcept { return center; }
        /// 데드존·경계까지 적용한 목표 가운데.
        const vec2& getGoal() const noexcept { return goal; }
        float getZoom() const noexcept { return zoom; }
        /// 마지막 update 의 흔들기 자리(화면 픽셀)·각.
        const vec2& getShakeOffset() const noexcept { return shakeOffset; }
        float getShakeAngle() const noexcept { return shakeAngle; }
        /// transform 에 쓴 값: 화면 왼쪽 위의 월드 점·각.
        const vec2& getTopLeft() const noexcept { return topLeft; }
        /// 누적 시간(ns).
        uint64_t getTime() const noexcept { return timeNs; }

    private:
        enum class FollowMode : uint8_t { NONE, POINT, TRANSFORM };

        /// 대상 자리. 없으면 false.
        bool targetPosition(vec2* out) const;
        /// goal·center 를 경계로 자름.
        void clampToBounds();
        /// 흔들기 자리·각을 셈(trauma·timeNs).
        void computeShake();
        /// transform 을 씀.
        void write();

        TransformTap<2> targetTap;
        vec2 point{ 0, 0 };
        FollowMode followMode = FollowMode::NONE;
        vec2 viewSize{ 640, 360 };
        vec2 deadHalf{ 0, 0 };
        vec2 deadOffset{ 0, 0 };
        float halfLife = 0.0f;
        float zoom = 1.0f;
        float zoomGoal = 1.0f;
        AABB2D bounds;
        vec2 shakeMax{ 12, 12 };
        float shakeMaxAngle = 0.05f;
        float shakeFrequency = 15.0f;
        float shakeDecay = 1.0f;
        uint32_t shakeSeed = 0;
        float trauma = 0.0f;
        bool pixelSnap = false;
        vec2 center{ 0, 0 };
        vec2 goal{ 0, 0 };
        vec2 shakeOffset{ 0, 0 };
        float shakeAngle = 0.0f;
        vec2 topLeft{ 0, 0 };
        uint64_t timeNs = 0;
    };
}

#endif // YR_CAMERA_RIG2D_H_
