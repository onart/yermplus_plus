// 2D 카메라 보조(yr_camera_rig2d.h). 그래픽스를 부르지 않습니다(단위 시험이 yr_transform.cpp 와 함께 링크).
#include "yr_camera_rig2d.h"
#include "../core/yr_log.h"

#include <cmath>

namespace yr {
    namespace {
        bool finite2(const vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }

        /// 정수 셋 → [-1, 1](섞기는 murmur3 끝손질 꼴).
        float lattice(uint32_t seed, uint32_t channel, uint32_t i) {
            uint32_t h = seed ^ (channel * 0x9E3779B9u) ^ (i * 0x85EBCA6Bu);
            h ^= h >> 16; h *= 0x7FEB352Du;
            h ^= h >> 15; h *= 0x846CA68Bu;
            h ^= h >> 16;
            return float(double(h) / 2147483647.5 - 1.0);
        }

        /// 매끄러운 1차원 값 잡음(격자 값 사이를 5차 보간), x 는 격자 단위.
        float noise(uint32_t seed, uint32_t channel, double x) {
            const double fl = std::floor(x);
            const double f = x - fl;
            const uint32_t i = uint32_t(int64_t(fl));
            const double fade = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
            const double a = lattice(seed, channel, i), b = lattice(seed, channel, i + 1u);
            return float(a + (b - a) * fade);
        }

        /// 한 축을 [lo + half, hi − half] 로(넓이가 모자라면 가운데).
        float clampAxis(float v, float lo, float hi, float half) {
            if (hi - lo <= 2.0f * half) { return (lo + hi) * 0.5f; }
            return v < lo + half ? lo + half : (v > hi - half ? hi - half : v);
        }
    }

    void CameraRig2D::setViewSize(const vec2& size) {
        if (!finite2(size) || !(size.x > 0.0f) || !(size.y > 0.0f)) { YR_DEBUG_ALERT("CameraRig2D::setViewSize: 양수 유한이 아님", size.x, size.y); return; }
        viewSize = size;
    }

    void CameraRig2D::follow(const vec2& p) {
        if (!finite2(p)) { YR_DEBUG_ALERT("CameraRig2D::follow: 유한하지 않은 점"); return; }
        targetTap.detach();
        point = p;
        followMode = FollowMode::POINT;
    }

    void CameraRig2D::stopFollowing() {
        targetTap.detach();
        followMode = FollowMode::NONE;
    }

    void CameraRig2D::setDeadZone(const vec2& halfSize, const vec2& offset) {
        if (!finite2(halfSize) || !finite2(offset) || halfSize.x < 0.0f || halfSize.y < 0.0f) {
            YR_DEBUG_ALERT("CameraRig2D::setDeadZone: 음수이거나 유한하지 않음");
            return;
        }
        deadHalf = halfSize;
        deadOffset = offset;
    }

    void CameraRig2D::setHalfLife(float seconds) {
        if (!std::isfinite(seconds) || seconds < 0.0f) { YR_DEBUG_ALERT("CameraRig2D::setHalfLife: 음수이거나 유한하지 않음", seconds); return; }
        halfLife = seconds;
    }

    void CameraRig2D::setZoom(float z, bool instant) {
        if (!std::isfinite(z) || !(z > 0.0f)) { YR_DEBUG_ALERT("CameraRig2D::setZoom: 양수 유한이 아님", z); return; }
        zoomGoal = z;
        if (instant) { zoom = z; }
    }

    void CameraRig2D::setBounds(const AABB2D& b) {
        const bool off = !(b.min.x < b.max.x) || !(b.min.y < b.max.y);
        if (!off && (!finite2(b.min) || !finite2(b.max))) { YR_DEBUG_ALERT("CameraRig2D::setBounds: 유한하지 않음"); return; }
        bounds = off ? AABB2D() : b;
    }

    void CameraRig2D::setShake(const vec2& maxOffset, float maxAngle, float frequency, float decayPerSecond, uint32_t seed) {
        if (!finite2(maxOffset) || !std::isfinite(maxAngle) || !std::isfinite(frequency) || !(frequency > 0.0f) ||
            !std::isfinite(decayPerSecond) || decayPerSecond < 0.0f) {
            YR_DEBUG_ALERT("CameraRig2D::setShake: 잘못된 값");
            return;
        }
        shakeMax = maxOffset;
        shakeMaxAngle = maxAngle;
        shakeFrequency = frequency;
        shakeDecay = decayPerSecond;
        shakeSeed = seed;
    }

    void CameraRig2D::addShake(float amount) {
        if (!std::isfinite(amount)) { return; }
        const float t = trauma + amount;
        trauma = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    }

    bool CameraRig2D::targetPosition(vec2* out) const {
        if (followMode == FollowMode::POINT) { *out = point; return true; }
        if (followMode == FollowMode::TRANSFORM && targetTap.hasParent()) {
            const cmat3 m = targetTap.getGlobalTransform();
            *out = vec2(m.at(0, 2), m.at(1, 2));
            return finite2(*out);
        }
        return false;
    }

    void CameraRig2D::clampToBounds() {
        if (!(bounds.min.x < bounds.max.x) || !(bounds.min.y < bounds.max.y)) { return; }
        const float hx = viewSize.x * 0.5f / zoom, hy = viewSize.y * 0.5f / zoom;
        goal.x = clampAxis(goal.x, bounds.min.x, bounds.max.x, hx);
        goal.y = clampAxis(goal.y, bounds.min.y, bounds.max.y, hy);
        center.x = clampAxis(center.x, bounds.min.x, bounds.max.x, hx);
        center.y = clampAxis(center.y, bounds.min.y, bounds.max.y, hy);
    }

    void CameraRig2D::computeShake() {
        const float a = trauma * trauma;
        if (a <= 0.0f) { shakeOffset = vec2(0, 0); shakeAngle = 0.0f; return; }
        const double x = double(timeNs) * 1e-9 * double(shakeFrequency);
        shakeOffset = vec2(shakeMax.x * a * noise(shakeSeed, 0, x), shakeMax.y * a * noise(shakeSeed, 1, x));
        shakeAngle = shakeMaxAngle * a * noise(shakeSeed, 2, x);
    }

    void CameraRig2D::write() {
        // 화면 점 s 의 월드 점 = center + R × (s − viewSize/2 + 흔들기 자리) / zoom → 왼쪽 위(s = 0).
        const float c = std::cos(shakeAngle), s = std::sin(shakeAngle);
        const float dx = (shakeOffset.x - viewSize.x * 0.5f) / zoom, dy = (shakeOffset.y - viewSize.y * 0.5f) / zoom;
        vec2 tl(center.x + c * dx - s * dy, center.y + s * dx + c * dy);
        if (pixelSnap) { tl = vec2(std::round(tl.x * zoom) / zoom, std::round(tl.y * zoom) / zoom); }
        topLeft = tl;
        transform.setLocalPosition(tl);
        transform.setLocalRotation(complex(c, s));
        transform.setLocalUniformScale(1.0f / zoom);
    }

    void CameraRig2D::snap() {
        zoom = zoomGoal;
        vec2 t;
        if (targetPosition(&t)) { goal = vec2(t.x - deadOffset.x / zoom, t.y - deadOffset.y / zoom); }
        center = goal;
        clampToBounds();
        computeShake();
        write();
    }

    void CameraRig2D::update(uint64_t dtNs) {
        timeNs += dtNs;
        const double dt = double(dtNs) * 1e-9;
        if (trauma > 0.0f) {
            const double t = double(trauma) - double(shakeDecay) * dt;
            trauma = t > 0.0 ? float(t) : 0.0f;
        }
        // 대상 → 데드존(goal 을 가장 적게 옮김).
        vec2 t;
        if (targetPosition(&t)) {
            const float bx = goal.x + deadOffset.x / zoom, by = goal.y + deadOffset.y / zoom;
            const float hx = deadHalf.x / zoom, hy = deadHalf.y / zoom;
            const float dx = t.x - bx, dy = t.y - by;
            if (dx > hx) { goal.x += dx - hx; } else if (dx < -hx) { goal.x += dx + hx; }
            if (dy > hy) { goal.y += dy - hy; } else if (dy < -hy) { goal.y += dy + hy; }
        }
        // 부드럽게: 남은 차 × 2^(−dt / 반감기).
        if (halfLife > 0.0f) {
            const double keep = std::exp2(-dt / double(halfLife));
            zoom = float(std::exp(std::log(double(zoomGoal)) + (std::log(double(zoom)) - std::log(double(zoomGoal))) * keep));
            center = vec2(float(double(goal.x) + (double(center.x) - double(goal.x)) * keep),
                          float(double(goal.y) + (double(center.y) - double(goal.y)) * keep));
        } else {
            zoom = zoomGoal;
            center = goal;
        }
        clampToBounds();
        computeShake();
        write();
    }
}
