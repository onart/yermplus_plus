#include "yr_mask2d.h"

#include <cmath>

namespace yr {
    Mask2D Mask2D::fromRect(const Texture* texture, const Sampler* sampler, const AABB2D& world) {
        Mask2D m;
        m.texture = texture;
        m.sampler = sampler;
        const float w = world.max.x - world.min.x, h = world.max.y - world.min.y;
        if (w > 0.0f && h > 0.0f) {
            // u = (x − min.x) / w, v = (y − min.y) / h.
            m.worldToMask.entry[0] = 1.0f / w;
            m.worldToMask.entry[1] = 0.0f;
            m.worldToMask.entry[4] = 0.0f;
            m.worldToMask.entry[5] = 1.0f / h;
            m.worldToMask.entry[8] = -world.min.x / w;
            m.worldToMask.entry[9] = -world.min.y / h;
        }
        return m;
    }

    vec2 Mask2D::maskUv(const vec2& p) const noexcept {
        const float* e = worldToMask.entry;
        return vec2(e[0] * p.x + e[4] * p.y + e[8], e[1] * p.x + e[5] * p.y + e[9]);
    }

    bool Mask2D::isValid() const noexcept {
        if (!texture || uint32_t(channel) > uint32_t(MaskChannel::ALPHA)) { return false; }
        const float* e = worldToMask.entry;
        const int used[6] = { 0, 1, 4, 5, 8, 9 };
        for (int i : used) { if (!std::isfinite(e[i])) { return false; } }
        return true;
    }

    namespace detail {
        void packMask(const Mask2D& m, vec4 out[MASK_VECTORS]) noexcept {
            const float* e = m.worldToMask.entry;
            out[0] = vec4(e[0], e[4], e[8], 0.0f);
            out[1] = vec4(e[1], e[5], e[9], 0.0f);
            out[2] = vec4(m.channel == MaskChannel::ALPHA ? 1.0f : 0.0f, m.invert ? 1.0f : 0.0f, 0.0f, 0.0f);
        }
    }
}
