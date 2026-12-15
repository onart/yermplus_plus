#include "yr_tool_gizmo2d.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <limits>

namespace yr::tool {

    Affine2D Affine2D::from(const cmat3& m) {
        Affine2D a;
        a.x = vec2(m.entry[0], m.entry[1]);
        a.y = vec2(m.entry[4], m.entry[5]);
        a.t = vec2(m.entry[8], m.entry[9]);
        return a;
    }

    bool Affine2D::inverse(Affine2D* out) const {
        const float d = det();
        if (!(std::fabs(d) > 1e-20f) || !std::isfinite(d)) {
            *out = Affine2D();
            return false;
        }
        const float k = 1.0f / d;
        Affine2D r;
        r.x = vec2(y.y * k, -x.y * k);
        r.y = vec2(-y.x * k, x.x * k);
        r.t = -r.vector(t);
        *out = r;
        return true;
    }

    Affine2D Affine2D::operator*(const Affine2D& o) const {
        Affine2D r;
        r.x = vector(o.x);
        r.y = vector(o.y);
        r.t = point(o.t);
        return r;
    }

    bool GizmoView2D::set(const Affine2D& worldToPixel, const vec2& viewportPixels) {
        toPixel = worldToPixel;
        viewport = viewportPixels;
        return toPixel.inverse(&toWorld);
    }

    float GizmoView2D::worldPerPixel() const {
        const float w = toWorld.x.length();
        return std::isfinite(w) && w > 0.0f ? w : 1.0f;
    }

    void Gizmo2D::place(const vec2& origin, float angle) {
        origin_ = origin;
        angle_ = angle;
    }

    vec2 Gizmo2D::axis(int i) const {
        const float c = std::cos(angle_), s = std::sin(angle_);
        return i <= 0 ? vec2(c, s) : vec2(-s, c);
    }

    vec2 Gizmo2D::screenAxis(const GizmoView2D& view, int i) const {
        const vec2 d = view.toPixel.vector(axis(i));
        const float len = d.length();
        if (!(len > 1e-12f) || !std::isfinite(len)) { return i <= 0 ? vec2(1, 0) : vec2(0, 1); }
        return vec2(d.x / len, d.y / len);
    }

    namespace {
        /// 점 p 와 선분 a–b 의 거리.
        float segmentDistance(const vec2& p, const vec2& a, const vec2& b) {
            const vec2 ab = b - a;
            const float e = ab.dot(ab);
            const float u = e > 1e-12f ? yr::clamp((p - a).dot(ab) / e, 0.0f, 1.0f) : 0.0f;
            return (p - (a + ab * u)).length();
        }
    }

    Gizmo2DHandle Gizmo2D::hit(const GizmoView2D& view, const vec2& pixel) const {
        const vec2 o = view.toPixel.point(origin_);
        const vec2 a[2] = { screenAxis(view, 0), screenAxis(view, 1) };
        const float L = SIZE_PIXELS, H = HIT_PIXELS;
        const Gizmo2DHandle axisHandles[2] = { Gizmo2DHandle::X, Gizmo2DHandle::Y };
        const bool pivotOn = pivotHandle && mode != GizmoMode::SCALE;
        if (pivotOn && (pixel - o).length() <= H) { return Gizmo2DHandle::PIVOT; }
        if (mode == GizmoMode::MOVE) {
            // 사분면 네모: 두 축 성분이 0.2L–0.45L
            const vec2 r = pixel - o;
            const float u = r.dot(a[0]), v = r.dot(a[1]);
            if (u >= 0.2f * L && u <= 0.45f * L && v >= 0.2f * L && v <= 0.45f * L) { return Gizmo2DHandle::CENTER; }
            Gizmo2DHandle best = Gizmo2DHandle::NONE;
            float bestD = H;
            for (int i = 0; i < 2; ++i) {
                const float d = segmentDistance(pixel, o + a[i] * (0.15f * L), o + a[i] * (1.15f * L));
                if (d <= bestD) {
                    bestD = d;
                    best = axisHandles[i];
                }
            }
            return best;
        }
        if (mode == GizmoMode::ROTATE) {
            return std::fabs((pixel - o).length() - L) <= H ? Gizmo2DHandle::RING : Gizmo2DHandle::NONE;
        }
        // 크기: 원점 상자, 축 끝 상자, 축 선
        const vec2 r = pixel - o;
        if (std::fabs(r.dot(a[0])) <= 0.09f * L && std::fabs(r.dot(a[1])) <= 0.09f * L) { return Gizmo2DHandle::CENTER; }
        Gizmo2DHandle best = Gizmo2DHandle::NONE;
        float bestD = H;
        for (int i = 0; i < 2; ++i) {
            const vec2 e = o + a[i] * L;
            const vec2 q = pixel - e;
            if (std::fabs(q.dot(a[0])) <= 0.08f * L && std::fabs(q.dot(a[1])) <= 0.08f * L) { return axisHandles[i]; }
            const float d = segmentDistance(pixel, o + a[i] * (0.15f * L), e);
            if (d <= bestD) {
                bestD = d;
                best = axisHandles[i];
            }
        }
        return best;
    }

    bool Gizmo2D::beginDrag(Gizmo2DHandle handle, const GizmoView2D& view, const vec2& pixel) {
        active_ = Gizmo2DHandle::NONE;
        if (handle == Gizmo2DHandle::NONE || !std::isfinite(pixel.x) || !std::isfinite(pixel.y)) { return false; }
        dragMode_ = handle == Gizmo2DHandle::BODY ? GizmoMode::MOVE : mode;
        dragAxes_[0] = axis(0);
        dragAxes_[1] = axis(1);
        dragOrigin_ = origin_;
        dragStartPixel_ = pixel;
        dragStart_ = view.toWorld.point(pixel);
        dragUnit_ = SIZE_PIXELS * view.worldPerPixel();
        dragAngle_ = 0.0f;
        dragLast_ = dragStart_ - dragOrigin_;
        last_ = Gizmo2DDelta();
        last_.pivotTo = origin_;
        if (handle == Gizmo2DHandle::RING && dragLast_.length2() < 1e-20f) { return false; }
        active_ = handle;
        return true;
    }

    Gizmo2DDelta Gizmo2D::drag(const GizmoView2D& view, const vec2& pixel, const GizmoSnap* snap) {
        if (active_ == Gizmo2DHandle::NONE || !std::isfinite(pixel.x) || !std::isfinite(pixel.y)) { return last_; }
        const vec2 p = view.toWorld.point(pixel);
        Gizmo2DDelta d;
        d.pivotTo = dragOrigin_;
        const float moveStep = snap ? snap->move : 0.0f;
        const float rotateStep = snap ? snap->rotate * 0.0174532925f : 0.0f;
        const float scaleStep = snap ? snap->scale : 0.0f;
        const int axisIndex = active_ == Gizmo2DHandle::X ? 0 : active_ == Gizmo2DHandle::Y ? 1 : -1;
        if (active_ == Gizmo2DHandle::PIVOT) {
            vec2 to = dragOrigin_ + (p - dragStart_);
            if (moveStep > 0.0f) { to = vec2(std::round(to.x / moveStep) * moveStep, std::round(to.y / moveStep) * moveStep); }
            d.pivotTo = to;
        }
        else if (dragMode_ == GizmoMode::MOVE) {
            const vec2 delta = p - dragStart_;
            if (axisIndex >= 0) {
                float m = delta.dot(dragAxes_[axisIndex]);
                if (moveStep > 0.0f) { m = std::round(m / moveStep) * moveStep; }
                d.move = dragAxes_[axisIndex] * m;
            }
            else if (moveStep > 0.0f) {
                for (int i = 0; i < 2; ++i) { d.move += dragAxes_[i] * (std::round(delta.dot(dragAxes_[i]) / moveStep) * moveStep); }
            }
            else { d.move = delta; }
        }
        else if (dragMode_ == GizmoMode::ROTATE) {
            const vec2 v = p - dragOrigin_;
            if (v.length2() < 1e-20f) { return last_; }
            dragAngle_ += std::atan2(dragLast_.x * v.y - dragLast_.y * v.x, dragLast_.dot(v));
            dragLast_ = v;
            float angle = dragAngle_;
            if (rotateStep > 0.0f) { angle = std::round(angle / rotateStep) * rotateStep; }
            d.rotate = angle;
        }
        else {
            float f = 1.0f;
            if (axisIndex >= 0) {
                const vec2& ax = dragAxes_[axisIndex];
                const float s0 = (dragStart_ - dragOrigin_).dot(ax), s1 = (p - dragOrigin_).dot(ax);
                f = std::fabs(s0) > 0.05f * dragUnit_ ? s1 / s0 : 1.0f + (s1 - s0) / dragUnit_;
            }
            else { f = 1.0f + (pixel.x - dragStartPixel_.x) / SIZE_PIXELS; }
            if (scaleStep > 0.0f) { f = 1.0f + std::round((f - 1.0f) / scaleStep) * scaleStep; }
            if (std::fabs(f) < 0.001f) { f = f < 0.0f ? -0.001f : 0.001f; }
            if (axisIndex >= 0) { d.scale[size_t(axisIndex)] = f; }
            else { d.scale = vec2(f, f); }
        }
        last_ = d;
        return d;
    }

    Gizmo2D::Local Gizmo2D::apply(const Local& start, const Affine2D& parentGlobal, const Gizmo2DDelta& d) {
        Local out = start;
        Affine2D inv;
        parentGlobal.inverse(&inv);
        out.position = start.position + inv.vector(d.move);
        out.rotation = start.rotation + (parentGlobal.det() < 0.0f ? -d.rotate : d.rotate);
        out.scale = vec2(start.scale.x * d.scale.x, start.scale.y * d.scale.y);
        return out;
    }
}
