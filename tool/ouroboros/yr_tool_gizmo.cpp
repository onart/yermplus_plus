#include "yr_tool_gizmo.h"

#include "../../src/math/yr_projection.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <limits>

namespace yr::tool {

    float GizmoView::worldPerPixel(const vec3& p) const {
        const float h = viewport.y > 0.0f ? viewport.y : 1.0f;
        if (!perspective) { return orthoHeight / h; }
        const float depth = yr::max((p - eye).dot(forward), 1e-4f);
        return depth * 2.0f * std::tan(fovY * 0.5f) / h;
    }

    bool GizmoView::ray(const vec2& pixel, Ray3D* out) const {
        return screenRay(invViewProj, pixel, viewport, ClipConvention::STANDARD, out);
    }

    void Gizmo::place(const vec3& origin, const quat& axes) {
        origin_ = origin;
        axes_ = axes;
    }

    vec3 Gizmo::axis(int i) const {
        const vec3 unitAxes[3] = { vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1) };
        return axes_.rotate(unitAxes[i < 0 ? 0 : i > 2 ? 2 : i]);
    }

    float Gizmo::unit(const GizmoView& view) const {
        const float u = SIZE_PIXELS * view.worldPerPixel(origin_);
        return std::isfinite(u) && u > 0.0f ? u : 1.0f;
    }

    GizmoHandle Gizmo::hit(const GizmoView& view, const Ray3D& r) const {
        const vec3 ro(r.origin);
        const vec3 rd = vec3(r.direction).normal();
        if (!std::isfinite(rd.length2())) { return GizmoHandle::NONE; }
        const float k = unit(view);
        // 광선(t ≥ 0)과 선분 a–b 의 가장 가까운 거리와 그때의 광선 매개변수 t(Ericson 의 선분–선분, 광선 쪽은 위로 열림)
        auto segment = [&](const vec3& a, const vec3& b, float* t) -> float {
            const vec3 d2 = b - a, w = ro - a;
            const float e = d2.dot(d2), f = d2.dot(w), c = rd.dot(w), bb = rd.dot(d2);
            float s = 0.0f, u = 0.0f;
            if (e <= 1e-12f) { s = yr::max(-c, 0.0f); }
            else {
                const float denom = e - bb * bb;
                s = denom > 1e-9f ? yr::max((bb * f - c * e) / denom, 0.0f) : 0.0f;
                u = (bb * s + f) / e;
                if (u < 0.0f) {
                    u = 0.0f;
                    s = yr::max(-c, 0.0f);
                }
                else if (u > 1.0f) {
                    u = 1.0f;
                    s = yr::max(bb - c, 0.0f);
                }
            }
            *t = s;
            return (ro + rd * s - (a + d2 * u)).length();
        };
        auto sphere = [&](const vec3& c, float radius, float* t) -> bool {
            const vec3 m = ro - c;
            const float b = m.dot(rd), cc = m.dot(m) - radius * radius;
            if (cc > 0.0f && b > 0.0f) { return false; }
            const float disc = b * b - cc;
            if (disc < 0.0f) { return false; }
            *t = yr::max(-b - std::sqrt(disc), 0.0f);
            return true;
        };
        auto plane = [&](const vec3& p0, const vec3& n, float* t, vec3* p) -> bool {
            const float denom = rd.dot(n);
            if (std::fabs(denom) < 1e-6f) { return false; }
            const float s = (p0 - ro).dot(n) / denom;
            if (!(s >= 0.0f)) { return false; }
            *t = s;
            *p = ro + rd * s;
            return true;
        };
        GizmoHandle best = GizmoHandle::NONE;
        float bestT = std::numeric_limits<float>::max();
        auto take = [&](GizmoHandle h, float t) {
            if (t < bestT) {
                bestT = t;
                best = h;
            }
        };
        const vec3 a[3] = { axis(0), axis(1), axis(2) };
        const GizmoHandle axisHandles[3] = { GizmoHandle::X, GizmoHandle::Y, GizmoHandle::Z };
        const vec3& o = origin_;
        float t = 0.0f;
        if (mode == GizmoMode::MOVE) {
            if (sphere(o, 0.14f * k, &t)) { return GizmoHandle::CENTER; }
            for (int i = 0; i < 3; ++i) {
                if (segment(o + a[i] * (0.2f * k), o + a[i] * (1.15f * k), &t) < 0.08f * k) { take(axisHandles[i], t); }
            }
            // 평면 손잡이: (법선 축, 첫 축, 둘째 축)
            const int planes[3][3] = { { 2, 0, 1 }, { 0, 1, 2 }, { 1, 2, 0 } };
            const GizmoHandle planeHandles[3] = { GizmoHandle::XY, GizmoHandle::YZ, GizmoHandle::ZX };
            for (int i = 0; i < 3; ++i) {
                vec3 p;
                if (!plane(o, a[planes[i][0]], &t, &p)) { continue; }
                const float u = (p - o).dot(a[planes[i][1]]), v = (p - o).dot(a[planes[i][2]]);
                if (u >= 0.25f * k && u <= 0.55f * k && v >= 0.25f * k && v <= 0.55f * k) { take(planeHandles[i], t); }
            }
        }
        else if (mode == GizmoMode::ROTATE) {
            const vec3 toCam = view.perspective ? (view.eye - o).normal() : -view.forward;
            constexpr int SEGMENTS = 64;
            for (int i = 0; i < 4; ++i) {
                // 고리 i: 법선 축 i(i = 3 은 화면 고리 — 카메라를 마주봄), 반지름 1(화면 고리 1.2)
                const vec3 n = i < 3 ? a[i] : toCam;
                const float radius = (i < 3 ? 1.0f : 1.2f) * k;
                vec3 u = std::fabs(n.y) < 0.9f ? vec3(0, 1, 0).cross(n) : vec3(1, 0, 0).cross(n);
                u.normalize();
                const vec3 v = n.cross(u);
                vec3 prev = o + u * radius;
                for (int s = 1; s <= SEGMENTS; ++s) {
                    const float ang = 6.28318531f * float(s) / float(SEGMENTS);
                    const vec3 cur = o + (u * std::cos(ang) + v * std::sin(ang)) * radius;
                    const vec3 mid = (prev + cur) * 0.5f;
                    // 축 고리는 앞쪽 반만(그리기와 같음)
                    if (i == 3 || (mid - o).dot(toCam) >= -0.02f * k) {
                        if (segment(prev, cur, &t) < 0.07f * k) { take(i < 3 ? axisHandles[i] : GizmoHandle::SCREEN, t); }
                    }
                    prev = cur;
                }
            }
        }
        else {
            if (sphere(o, 0.16f * k, &t)) { return GizmoHandle::CENTER; }
            for (int i = 0; i < 3; ++i) {
                if (sphere(o + a[i] * k, 0.12f * k, &t)) { take(axisHandles[i], t); }
                else if (segment(o + a[i] * (0.2f * k), o + a[i] * (0.95f * k), &t) < 0.07f * k) { take(axisHandles[i], t); }
            }
        }
        return best;
    }

    bool Gizmo::beginDrag(GizmoHandle handle, const GizmoView& view, const Ray3D& r) {
        active_ = GizmoHandle::NONE;
        if (handle == GizmoHandle::NONE) { return false; }
        const vec3 ro(r.origin);
        const vec3 rd = vec3(r.direction).normal();
        if (!std::isfinite(rd.length2())) { return false; }
        for (int i = 0; i < 3; ++i) { dragAxes_[i] = axis(i); }
        dragOrigin_ = origin_;
        dragUnit_ = unit(view);
        dragRight_ = view.right;
        dragAngle_ = 0.0f;
        last_ = GizmoDelta();
        const vec3 toCam = view.perspective ? (view.eye - origin_).normal() : -view.forward;
        const int axisIndex = handle == GizmoHandle::X ? 0 : handle == GizmoHandle::Y ? 1 : handle == GizmoHandle::Z ? 2 : -1;
        const bool axisDrag = axisIndex >= 0 && mode != GizmoMode::ROTATE;
        if (axisDrag) {
            // 축 위 가장 가까운 점의 매개변수(선–선)
            const vec3& ax = dragAxes_[axisIndex];
            const vec3 w = dragOrigin_ - ro;
            const float b = ax.dot(rd), denom = 1.0f - b * b;
            if (denom < 1e-6f) { return false; }
            dragNormal_ = ax;
            dragParam_ = (b * rd.dot(w) - ax.dot(w)) / denom;
        }
        else {
            // 끌기 면: 평면 손잡이 = 그 평면, 회전 = 축의 평면, 가운데·화면 고리 = 카메라를 마주보는 평면
            if (handle == GizmoHandle::XY) { dragNormal_ = dragAxes_[2]; }
            else if (handle == GizmoHandle::YZ) { dragNormal_ = dragAxes_[0]; }
            else if (handle == GizmoHandle::ZX) { dragNormal_ = dragAxes_[1]; }
            else if (axisIndex >= 0) { dragNormal_ = dragAxes_[axisIndex]; }
            else { dragNormal_ = toCam; }
            const float denom = rd.dot(dragNormal_);
            if (std::fabs(denom) < 1e-6f) { return false; }
            const float s = (dragOrigin_ - ro).dot(dragNormal_) / denom;
            if (!(s >= 0.0f)) { return false; }
            dragStart_ = ro + rd * s;
            dragLast_ = dragStart_ - dragOrigin_;
            if (mode == GizmoMode::ROTATE && dragLast_.length2() < 1e-12f) { return false; }
        }
        active_ = handle;
        return true;
    }

    GizmoDelta Gizmo::drag(const GizmoView& view, const Ray3D& r, const GizmoSnap* snap) {
        (void)view;
        if (active_ == GizmoHandle::NONE) { return last_; }
        const vec3 ro(r.origin);
        const vec3 rd = vec3(r.direction).normal();
        if (!std::isfinite(rd.length2())) { return last_; }
        GizmoDelta d;
        const int axisIndex = active_ == GizmoHandle::X ? 0 : active_ == GizmoHandle::Y ? 1 : active_ == GizmoHandle::Z ? 2 : -1;
        const bool axisDrag = axisIndex >= 0 && mode != GizmoMode::ROTATE;
        float s = 0.0f;
        vec3 p;
        if (axisDrag) {
            const vec3& ax = dragNormal_;
            const vec3 w = dragOrigin_ - ro;
            const float b = ax.dot(rd), denom = 1.0f - b * b;
            if (denom < 1e-6f) { return last_; }
            s = (b * rd.dot(w) - ax.dot(w)) / denom;
            if (!std::isfinite(s)) { return last_; }
        }
        else {
            const float denom = rd.dot(dragNormal_);
            if (std::fabs(denom) < 1e-6f) { return last_; }
            const float t = (dragOrigin_ - ro).dot(dragNormal_) / denom;
            if (!(t >= 0.0f) || !std::isfinite(t)) { return last_; }
            p = ro + rd * t;
        }
        const float moveStep = snap ? snap->move : 0.0f;
        const float rotateStep = snap ? snap->rotate * 0.0174532925f : 0.0f;
        const float scaleStep = snap ? snap->scale : 0.0f;
        if (mode == GizmoMode::MOVE) {
            if (axisDrag) {
                float m = s - dragParam_;
                if (moveStep > 0.0f) { m = std::round(m / moveStep) * moveStep; }
                d.move = dragNormal_ * m;
            }
            else {
                const vec3 delta = p - dragStart_;
                if (moveStep > 0.0f) {
                    for (int i = 0; i < 3; ++i) { d.move += dragAxes_[i] * (std::round(delta.dot(dragAxes_[i]) / moveStep) * moveStep); }
                }
                else { d.move = delta; }
            }
        }
        else if (mode == GizmoMode::ROTATE) {
            const vec3 v = p - dragOrigin_;
            if (v.length2() < 1e-12f) { return last_; }
            dragAngle_ += std::atan2(dragLast_.cross(v).dot(dragNormal_), dragLast_.dot(v));
            dragLast_ = v;
            float angle = dragAngle_;
            if (rotateStep > 0.0f) { angle = std::round(angle / rotateStep) * rotateStep; }
            d.rotate = quat::rotationByUnit(dragNormal_, angle);
        }
        else {
            float f = 1.0f;
            if (axisDrag) { f = std::fabs(dragParam_) > 0.05f * dragUnit_ ? s / dragParam_ : 1.0f + (s - dragParam_) / dragUnit_; }
            else { f = 1.0f + (p - dragStart_).dot(dragRight_) / dragUnit_; }
            if (scaleStep > 0.0f) { f = 1.0f + std::round((f - 1.0f) / scaleStep) * scaleStep; }
            if (std::fabs(f) < 0.001f) { f = f < 0.0f ? -0.001f : 0.001f; }
            if (axisDrag) { d.scale[size_t(axisIndex)] = f; }
            else { d.scale = vec3(f); }
        }
        last_ = d;
        return d;
    }

    Gizmo::Local Gizmo::apply(const Local& start, const cmat4& parentGlobal, const GizmoDelta& d) {
        Local out = start;
        cmat4 inv;
        if (!parentGlobal.affineInverse(&inv)) { inv = cmat4(); }
        out.position = start.position + vec3(inv * vec4(d.move, 0.0f));
        vec3 pt, ps;
        quat pr;
        if (!decompose(parentGlobal, &pt, &pr, &ps)) { pr = quat(); }
        out.rotation = (pr.conjugate() * d.rotate * pr * start.rotation).normal();
        out.scale = start.scale * d.scale;
        return out;
    }
}
