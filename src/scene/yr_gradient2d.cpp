#include "yr_gradient2d.h"

#include <cmath>

namespace yr {
    bool Gradient2D::isValid() const noexcept {
        if (uint32_t(kind) > uint32_t(GradientKind::ANGULAR) || uint32_t(spread) > uint32_t(GradientSpread::REFLECT)) { return false; }
        if (stopCount < 1 || stopCount > MAX_STOPS) { return false; }
        if (!(std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(b.x) && std::isfinite(b.y))) { return false; }
        for (uint32_t i = 0; i < stopCount; ++i) {
            if (!(stops[i] >= 0.0f && stops[i] <= 1.0f)) { return false; }
            if (i && stops[i] < stops[i - 1]) { return false; }
        }
        if (kind == GradientKind::LINEAR && a.x == b.x && a.y == b.y) { return false; }
        if (kind == GradientKind::RADIAL && !(b.x > 0.0f && b.y > 0.0f)) { return false; }
        return true;
    }

    namespace detail {
        bool packGradient(const Gradient2D& g, vec4 out[GRADIENT_VECTORS]) noexcept {
            if (!g.isValid()) { return false; }
            switch (g.kind) {
            case GradientKind::LINEAR: {
                const vec2 d(g.b.x - g.a.x, g.b.y - g.a.y);
                const float inv = 1.0f / (d.x * d.x + d.y * d.y);
                out[0] = vec4(g.a.x, g.a.y, d.x * inv, d.y * inv);
                break;
            }
            case GradientKind::RADIAL: out[0] = vec4(g.a.x, g.a.y, 1.0f / g.b.x, 1.0f / g.b.y); break;
            default: out[0] = vec4(g.a.x, g.a.y, g.b.x, 0.0f); break;
            }
            out[1] = vec4(float(uint32_t(g.kind)), float(uint32_t(g.spread)), float(g.stopCount), 0.0f);
            float pos[8], inv[8];
            for (uint32_t i = 0; i < 8; ++i) { pos[i] = g.stops[i < g.stopCount ? i : g.stopCount - 1]; }
            for (uint32_t i = 0; i < 8; ++i) {
                const float span = i + 1 < 8 ? pos[i + 1] - pos[i] : 0.0f;
                inv[i] = span > 0.0f ? 1.0f / span : 1e30f;   // 같은 위치: 뚝 끊김(넘으면 바로 다음 색)
            }
            out[2] = vec4(pos[0], pos[1], pos[2], pos[3]);
            out[3] = vec4(pos[4], pos[5], pos[6], pos[7]);
            out[4] = vec4(inv[0], inv[1], inv[2], inv[3]);
            out[5] = vec4(inv[4], inv[5], inv[6], inv[7]);
            for (uint32_t i = 0; i < 8; ++i) {
                const uint32_t c = g.colors[i < g.stopCount ? i : g.stopCount - 1];
                const float al = float(c >> 24) / 255.0f;
                out[6 + i] = vec4(float(c & 255u) / 255.0f * al, float((c >> 8) & 255u) / 255.0f * al, float((c >> 16) & 255u) / 255.0f * al, al);
            }
            return true;
        }
    }

    vec4 Gradient2D::colorAt(const vec2& p) const noexcept {
        vec4 v[detail::GRADIENT_VECTORS];
        if (!detail::packGradient(*this, v)) { return vec4(0, 0, 0, 0); }
        // sprite/gradient.glsl 의 yrGradient 와 같은 차례·식.
        float t;
        const float dx = p.x - v[0].x, dy = p.y - v[0].y;
        if (kind == GradientKind::LINEAR) { t = dx * v[0].z + dy * v[0].w; }
        else if (kind == GradientKind::RADIAL) { const float u = dx * v[0].z, w = dy * v[0].w; t = std::sqrt(u * u + w * w); }
        else {
            t = (std::atan2(dy, dx) - v[0].z) * 0.15915494f;   // 1 / 2π
            t = t - std::floor(t);
        }
        if (spread == GradientSpread::PAD) { t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t); }
        else if (spread == GradientSpread::REPEAT) { t = t - std::floor(t); }
        else { float u = t * 0.5f; u = u - std::floor(u); t = 1.0f - std::fabs(u * 2.0f - 1.0f); }
        const float* pos = &v[2].x;
        const float* inv = &v[4].x;
        vec4 c = v[6];
        for (uint32_t i = 0; i + 1 < stopCount; ++i) {
            float f = (t - pos[i]) * inv[i];
            f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
            const vec4& n = v[7 + i];
            c = vec4(c.x + (n.x - c.x) * f, c.y + (n.y - c.y) * f, c.z + (n.z - c.z) * f, c.w + (n.w - c.w) * f);
        }
        return c;
    }
}
