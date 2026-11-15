#include "yr_tool_camera.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>

namespace yr::tool {

    bool ToolCamera::setState(const State& s) {
        auto finite3 = [](const vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
        bool ok = true;
        State n = s;
        const State d;
        if (!finite3(n.pivot)) {
            n.pivot = d.pivot;
            ok = false;
        }
        if (!std::isfinite(n.rotation.x) || !std::isfinite(n.rotation.y)) {
            n.rotation = d.rotation;
            ok = false;
        }
        if (n.rotation.y > PITCH_LIMIT || n.rotation.y < -PITCH_LIMIT) {
            n.rotation.y = yr::clamp(n.rotation.y, -PITCH_LIMIT, PITCH_LIMIT);
            ok = false;
        }
        if (!std::isfinite(n.distance) || n.distance < MIN_DISTANCE || n.distance > MAX_DISTANCE) {
            n.distance = std::isfinite(n.distance) ? yr::clamp(n.distance, MIN_DISTANCE, MAX_DISTANCE) : d.distance;
            ok = false;
        }
        if (!std::isfinite(n.flySpeed) || n.flySpeed < MIN_FLY_SPEED || n.flySpeed > MAX_FLY_SPEED) {
            n.flySpeed = std::isfinite(n.flySpeed) ? yr::clamp(n.flySpeed, MIN_FLY_SPEED, MAX_FLY_SPEED) : d.flySpeed;
            ok = false;
        }
        state_ = n;
        // 위치는 늘 중심·거리·회전에서(받은 위치는 그것과 맞는지만 봄)
        state_.position = state_.pivot - forward() * state_.distance;
        if (!finite3(s.position) || s.position.distance(state_.position) > 1e-3f * yr::max(1.0f, state_.distance)) { ok = false; }
        return ok;
    }

    quat ToolCamera::rotation() const { return quat::fromEuler(state_.rotation.x, state_.rotation.y, 0.0f); }
    vec3 ToolCamera::forward() const { return rotation().rotate(vec3(0, 0, 1)); }
    vec3 ToolCamera::right() const { return rotation().rotate(vec3(1, 0, 0)); }
    vec3 ToolCamera::up() const { return rotation().rotate(vec3(0, 1, 0)); }

    void ToolCamera::orbit(float dx, float dy) {
        if (!std::isfinite(dx) || !std::isfinite(dy)) { return; }
        state_.rotation.x = std::remainder(state_.rotation.x + dx * ORBIT_PER_PIXEL, 6.28318531f);
        state_.rotation.y = yr::clamp(state_.rotation.y + dy * ORBIT_PER_PIXEL, -PITCH_LIMIT, PITCH_LIMIT);
        state_.position = state_.pivot - forward() * state_.distance;
    }

    void ToolCamera::pan(float dx, float dy, float worldPerPixel) {
        if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(worldPerPixel)) { return; }
        // 커서를 오른쪽으로 끌면 장면이 오른쪽으로 → 카메라는 왼쪽으로. 아래로 끌면(dy +) 카메라는 위로.
        const vec3 offset = (right() * -dx + up() * dy) * worldPerPixel;
        state_.pivot += offset;
        state_.position += offset;
    }

    void ToolCamera::dolly(float steps) {
        if (!std::isfinite(steps)) { return; }
        state_.distance = yr::clamp(state_.distance * std::pow(0.85f, steps), MIN_DISTANCE, MAX_DISTANCE);
        state_.position = state_.pivot - forward() * state_.distance;
    }

    void ToolCamera::look(float dx, float dy) {
        if (!std::isfinite(dx) || !std::isfinite(dy)) { return; }
        state_.rotation.x = std::remainder(state_.rotation.x + dx * ORBIT_PER_PIXEL, 6.28318531f);
        state_.rotation.y = yr::clamp(state_.rotation.y + dy * ORBIT_PER_PIXEL, -PITCH_LIMIT, PITCH_LIMIT);
        state_.pivot = state_.position + forward() * state_.distance;
    }

    void ToolCamera::fly(const vec3& move, float seconds) {
        const float len = move.length();
        if (!(len > 0.0f) || !std::isfinite(len) || !(seconds > 0.0f) || !std::isfinite(seconds)) { return; }
        const vec3 m = move / len;
        const vec3 offset = (right() * m.x + up() * m.y + forward() * m.z) * (state_.flySpeed * seconds);
        state_.position += offset;
        state_.pivot += offset;
    }

    void ToolCamera::changeFlySpeed(float steps) {
        if (!std::isfinite(steps)) { return; }
        state_.flySpeed = yr::clamp(state_.flySpeed * std::pow(1.2f, steps), MIN_FLY_SPEED, MAX_FLY_SPEED);
    }

    bool ToolCamera::frame(const AABB3D& box, float fovY, float aspect) {
        if (box.isEmpty() || !(fovY > 0.0f) || !(aspect > 0.0f)) { return false; }
        const vec3 lo(box.min), hi(box.max);
        if (!std::isfinite((hi - lo).length2()) || !std::isfinite(lo.length2())) { return false; }
        const vec3 center = (lo + hi) * 0.5f;
        const float radius = yr::max((hi - lo).length() * 0.5f, 0.05f);
        // 세로·가로 시야 중 좁은 쪽에 구가 들게
        const float half = yr::min(fovY * 0.5f, std::atan(std::tan(fovY * 0.5f) * aspect));
        state_.pivot = center;
        state_.distance = yr::clamp(radius / std::sin(half) * 1.05f, MIN_DISTANCE, MAX_DISTANCE);
        state_.position = state_.pivot - forward() * state_.distance;
        return true;
    }

    float ToolCamera::worldPerPixel(float fovY, float heightPixels) const {
        if (!(heightPixels > 0.0f)) { return 0.0f; }
        return 2.0f * state_.distance * std::tan(fovY * 0.5f) / heightPixels;
    }

    void ToolCamera::apply(Transform3D<>* t) const {
        t->setLocalPosition(state_.position);
        t->setLocalRotation(rotation());
        t->setLocalScale(vec3(1.0f));
    }
}
