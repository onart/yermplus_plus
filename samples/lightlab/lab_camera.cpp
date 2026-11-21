#include "lab_camera.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>

namespace yr::lab {

    void LabCamera::setHome(const vec3& position, const quat& rotation, float distance) {
        float yaw = 0.0f, pitch = 0.0f, roll = 0.0f;   // 기본 YXZ, 롤은 버림
        rotation.toEuler(&yaw, &pitch, &roll);
        State h;
        h.position = position;
        h.rotation = vec2(yaw, yr::clamp(pitch, -PITCH_LIMIT, PITCH_LIMIT));
        h.distance = yr::clamp(distance, MIN_DISTANCE, MAX_DISTANCE);
        h.flySpeed = state_.flySpeed;
        home_ = h;
        state_ = h;
        state_.pivot = state_.position + forward() * state_.distance;
        home_.pivot = state_.pivot;
    }

    void LabCamera::reset() {
        const float speed = state_.flySpeed;
        state_ = home_;
        state_.flySpeed = speed;
    }

    quat LabCamera::rotation() const { return quat::fromEuler(state_.rotation.x, state_.rotation.y, 0.0f); }
    vec3 LabCamera::forward() const { return rotation().rotate(vec3(0, 0, 1)); }
    vec3 LabCamera::right() const { return rotation().rotate(vec3(1, 0, 0)); }
    vec3 LabCamera::up() const { return rotation().rotate(vec3(0, 1, 0)); }

    void LabCamera::orbit(float dx, float dy) {
        if (!std::isfinite(dx) || !std::isfinite(dy)) { return; }
        state_.rotation.x = std::remainder(state_.rotation.x + dx * ORBIT_PER_PIXEL, 6.28318531f);
        state_.rotation.y = yr::clamp(state_.rotation.y + dy * ORBIT_PER_PIXEL, -PITCH_LIMIT, PITCH_LIMIT);
        state_.position = state_.pivot - forward() * state_.distance;
    }

    void LabCamera::pan(float dx, float dy, float worldPerPixel) {
        if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(worldPerPixel)) { return; }
        // 커서를 오른쪽으로 끌면 장면이 오른쪽으로 → 카메라는 왼쪽으로. 아래로 끌면(dy +) 카메라는 위로.
        const vec3 offset = (right() * -dx + up() * dy) * worldPerPixel;
        state_.pivot += offset;
        state_.position += offset;
    }

    void LabCamera::dolly(float steps) {
        if (!std::isfinite(steps)) { return; }
        state_.distance = yr::clamp(state_.distance * std::pow(0.85f, steps), MIN_DISTANCE, MAX_DISTANCE);
        state_.position = state_.pivot - forward() * state_.distance;
    }

    void LabCamera::look(float dx, float dy) {
        if (!std::isfinite(dx) || !std::isfinite(dy)) { return; }
        state_.rotation.x = std::remainder(state_.rotation.x + dx * ORBIT_PER_PIXEL, 6.28318531f);
        state_.rotation.y = yr::clamp(state_.rotation.y + dy * ORBIT_PER_PIXEL, -PITCH_LIMIT, PITCH_LIMIT);
        state_.pivot = state_.position + forward() * state_.distance;
    }

    void LabCamera::fly(const vec3& move, float seconds) {
        const float len = move.length();
        if (!(len > 0.0f) || !std::isfinite(len) || !(seconds > 0.0f) || !std::isfinite(seconds)) { return; }
        const vec3 m = len > 1.0f ? move / len : move;
        const vec3 offset = (right() * m.x + up() * m.y + forward() * m.z) * (state_.flySpeed * seconds);
        state_.position += offset;
        state_.pivot += offset;
    }

    void LabCamera::changeFlySpeed(float steps) {
        if (!std::isfinite(steps)) { return; }
        state_.flySpeed = yr::clamp(state_.flySpeed * std::pow(1.2f, steps), MIN_FLY_SPEED, MAX_FLY_SPEED);
    }

    void LabCamera::setFlySpeed(float speed) {
        if (!std::isfinite(speed)) { return; }
        state_.flySpeed = yr::clamp(speed, MIN_FLY_SPEED, MAX_FLY_SPEED);
    }

    float LabCamera::worldPerPixel(float fovY, float heightPixels) const {
        if (!(heightPixels > 0.0f)) { return 0.0f; }
        return 2.0f * state_.distance * std::tan(fovY * 0.5f) / heightPixels;
    }

    void LabCamera::apply(Transform3D<>* t) const {
        t->setLocalPosition(state_.position);
        t->setLocalRotation(rotation());
        t->setLocalScale(vec3(1.0f));
    }
}
