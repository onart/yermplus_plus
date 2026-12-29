#include "hb_edit.h"

#include "../../src/core/yr_log.h"

#include <cmath>
#include <cstring>

namespace yr::hb {
    namespace {
        constexpr float PICK_PIXELS = 14.0f;
        constexpr uint32_t SELECTED = 0xFFFFC060u, OTHER = 0xFFE0E0E0u, GUIDE = 0xFF40C8FFu, AXIS_COLOR = 0xFF60E080u;
        /// 가르마를 그리는 호(앞에서 위로, 라디안)와 그 손잡이의 자리.
        constexpr float PART_LOW = 0.95f, PART_HIGH = 1.75f, PART_HANDLE = 1.25f;
    }

    bool StyleEditor::project(const vec3& p, vec2* out, float* depth) const {
        const vec3 v = headRotation.rotate(p) + headPosition - view->eye;
        const float z = v.dot(view->forward);
        if (z < 0.01f) { return false; }
        out->x = (v.dot(view->right) / (view->tanX * z) + view->shiftX + 1.0f) * 0.5f * width;
        out->y = (1.0f - v.dot(view->up) / (view->tanY * z) - view->shiftY) * 0.5f * height;
        if (depth) { *depth = z; }
        return true;
    }

    bool StyleEditor::facesAway(const vec3& p) const {
        const vec3& r = groom->headRadii;
        const vec3 normal(p.x / (r.x * r.x), p.y / (r.y * r.y), p.z / (r.z * r.z));
        return headRotation.rotate(normal).dot(view->eye - headRotation.rotate(p) - headPosition) < 0.0f;
    }

    vec3 StyleEditor::onSurface(const vec3& d) const {
        const vec3& r = groom->headRadii;
        return vec3(d.x * r.x, d.y * r.y, d.z * r.z) * groom->headRatio(d);
    }

    vec3 StyleEditor::directionAt(const vec2& cursor) const {
        const float x = (cursor.x / width * 2.0f - 1.0f - view->shiftX) * view->tanX, y = (1.0f - cursor.y / height * 2.0f - view->shiftY) * view->tanY;
        const quat back = headRotation.conjugate();
        const vec3 from = back.rotate(view->eye - headPosition), ray = back.rotate(view->forward + view->right * x + view->up * y);
        const vec3& r = groom->headRadii;
        // 타원체를 단위 구로 편 자리에서. 겉면의 배율은 맞은 쪽의 것으로 몇 번 다시.
        const vec3 o(from.x / r.x, from.y / r.y, from.z / r.z), d(ray.x / r.x, ray.y / r.y, ray.z / r.z);
        const float a = d.dot(d), b = o.dot(d);
        vec3 hit = (o - d * (b / a)).normal();
        for (uint32_t i = 0; i < 3; ++i) {
            const float ratio = groom->headRatio(hit), inside = b * b - a * (o.dot(o) - ratio * ratio);
            if (inside <= 0.0f) { break; }
            hit = (o + d * ((-b - std::sqrt(inside)) / a)).normal();
        }
        return hit;
    }

    uint32_t StyleEditor::handles(const StyleParts& parts, Handle* out) const {
        uint32_t n = 0;
        switch (mode) {
        case EditMode::NONE: break;
        case EditMode::TIES:
            if (tie < parts.ties.size()) {
                const HairTie& t = parts.ties[tie];
                out[n++] = { Kind::AXIS, tie, t.position + t.axis.normal() * AXIS_LENGTH, false };
                const vec3 cap(t.region[1]);
                if (cap.length() > 1e-6f) {
                    const vec3 c = cap.normal();
                    const float w = t.region[1].w / cap.length();
                    // 범위의 가장자리는 눈에 가장 가까운 쪽에서 잡음.
                    const vec3 eye = headRotation.conjugate().rotate(view->eye - headPosition).normal();
                    vec3 side = eye - c * eye.dot(c);
                    if (side.length() < 1e-3f) { side = c.cross(std::fabs(c.y) < 0.9f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f)); }
                    const float s = 1.0f - w * w;
                    out[n++] = { Kind::RIM, tie, onSurface(c * w + side.normal() * std::sqrt(s > 0.0f ? s : 0.0f)), true };
                    out[n++] = { Kind::CAP, tie, onSurface(c), true };
                }
            }
            for (uint32_t i = 0; i < uint32_t(parts.ties.size()) && i < HairGroom::MAX_TIES; ++i) { out[n++] = { Kind::TIE, i, parts.ties[i].position, false }; }
            break;
        case EditMode::PART: {
            const float r = std::sqrt(1.0f - parts.part * parts.part);
            out[n++] = { Kind::PART, 0, onSurface(vec3(parts.part, r * std::sin(PART_HANDLE), r * std::cos(PART_HANDLE))), true };
            break;
        }
        case EditMode::HAIRLINE:
            for (uint32_t i = 0; i < 2 * HairGroom::HAIRLINE_KNOTS; ++i) {
                const uint32_t knot = i / 2;
                const float z = -1.0f + 2.0f * float(knot) / float(HairGroom::HAIRLINE_KNOTS - 1), h = parts.hairline[knot];
                const float r = std::sqrt(1.0f - h * h), across = 1.0f - z * z;
                const float x = std::sqrt(across > 0.0f ? across : 0.0f) * (i % 2 ? -1.0f : 1.0f);
                out[n++] = { Kind::LINE, knot, onSurface(vec3(x * r, h, z * r)), true };
            }
            break;
        default: YR_DEBUG_ALERT("StyleEditor: 모르는 모드", unsigned(mode)); return 0;
        }
        return n;
    }

    bool StyleEditor::press(const vec2& cursor, const StyleParts& parts) {
        held = Kind::NONE;
        if (!view || !groom) { return false; }
        Handle list[MAX_HANDLES];
        const uint32_t n = handles(parts, list);
        float best = PICK_PIXELS;
        for (uint32_t i = 0; i < n; ++i) {
            const Handle& h = list[i];
            vec2 at;
            float depth = 0.0f;
            // 등진 끝선의 점은 앞의 것과 겹쳐 보이므로 잡지 않음.
            if (!project(h.at, &at, &depth) || (h.kind == Kind::LINE && facesAway(h.at))) { continue; }
            const float far = (at - cursor).length();
            if (far >= best) { continue; }
            best = far;
            held = h.kind;
            heldIndex = h.index;
            heldDepth = depth;
            heldOffset = at - cursor;
        }
        if (held == Kind::NONE) { return false; }
        heldPartner = NONE;
        if (held == Kind::TIE || held == Kind::AXIS || held == Kind::CAP || held == Kind::RIM) {
            tie = heldIndex;
            if (mirror) { heldPartner = partnerOf(parts, tie); }
        }
        return true;
    }

    bool StyleEditor::drag(const vec2& cursor, StyleParts* parts) {
        if (held == Kind::NONE || !view || !groom) { return false; }
        const vec2 at = cursor + heldOffset;
        switch (held) {
        case Kind::TIE: case Kind::AXIS: case Kind::CAP: case Kind::RIM: {
            if (heldIndex >= parts->ties.size()) { held = Kind::NONE; return false; }
            HairTie& t = parts->ties[heldIndex];
            const HairTie before = t;
            const bool middle = mirror && heldPartner == NONE && std::fabs(before.position.x) < 1e-3f;
            if (held == Kind::TIE || held == Kind::AXIS) {
                // 잡은 깊이에서 화면과 나란히.
                const float x = (at.x / width * 2.0f - 1.0f - view->shiftX) * view->tanX, y = (1.0f - at.y / height * 2.0f - view->shiftY) * view->tanY;
                vec3 p = headRotation.conjugate().rotate(view->eye + (view->forward + view->right * x + view->up * y) * heldDepth - headPosition);
                if (middle) { p.x = 0.0f; }
                if (held == Kind::TIE) { t.position = p; }
                else if ((p - t.position).length() > 0.05f) { t.axis = (p - t.position).normal(); }
            }
            else {
                vec3 d = directionAt(at);
                const vec3 cap = vec3(t.region[1]).normal();
                if (held == Kind::CAP) {
                    if (middle && std::fabs(cap.x) < 1e-3f) { d.x = 0.0f; d = d.normal(); }
                    t.region[1] = vec4(d, t.region[1].w / vec3(t.region[1]).length());
                }
                else {
                    const float w = d.dot(cap);
                    t.region[1] = vec4(cap, w < -0.95f ? -0.95f : w > 0.95f ? 0.95f : w);
                }
            }
            if (heldPartner != NONE && heldPartner < parts->ties.size()) { copyMirrored(parts, heldIndex, heldPartner); }
            return std::memcmp(&before, &t, sizeof(HairTie)) != 0;
        }
        case Kind::PART: {
            const float x = directionAt(at).x, part = x < -0.5f ? -0.5f : x > 0.5f ? 0.5f : x;
            const bool changed = part != parts->part;
            parts->part = part;
            return changed;
        }
        case Kind::LINE: {
            const float y = directionAt(at).y, h = y < -0.9f ? -0.9f : y > 0.9f ? 0.9f : y;
            const bool changed = h != parts->hairline[heldIndex];
            parts->hairline[heldIndex] = h;
            return changed;
        }
        case Kind::NONE: default: YR_DEBUG_ALERT("StyleEditor: 모르는 손잡이", unsigned(held)); return false;
        }
    }

    uint32_t StyleEditor::partnerOf(const StyleParts& parts, uint32_t i) {
        if (i >= parts.ties.size() || std::fabs(parts.ties[i].position.x) < 1e-3f) { return NONE; }
        const vec3 p = parts.ties[i].position;
        for (uint32_t j = 0; j < uint32_t(parts.ties.size()); ++j) {
            const vec3 q = parts.ties[j].position;
            if (j != i && std::fabs(p.x + q.x) < 1e-3f && std::fabs(p.y - q.y) < 1e-3f && std::fabs(p.z - q.z) < 1e-3f) { return j; }
        }
        return NONE;
    }

    void StyleEditor::copyMirrored(StyleParts* parts, uint32_t from, uint32_t to) {
        HairTie t = parts->ties[from];
        t.position.x = -t.position.x;
        t.axis.x = -t.axis.x;
        t.region[0].x = -t.region[0].x;
        t.region[1].x = -t.region[1].x;
        // 꼭 한가운데의 뿌리가 어느 쪽에도 안 드는 일이 없게(뒤의 묶음이 조금 넓음).
        if (t.region[1].w == 0.0f) { t.region[1].w = -1e-6f; }
        parts->ties[to] = t;
    }

    void StyleEditor::dot(ui::DrawList* list, const vec3& p, float radius, uint32_t color, bool onHead) const {
        vec2 at;
        if (!project(p, &at, nullptr)) { return; }
        ui::Quad q;
        q.kind = ui::ItemKind::ROUND_RECT;
        q.rect = ui::Rect{ at.x - radius, at.y - radius, radius * 2.0f, radius * 2.0f };
        for (float& c : q.cornerRadius) { c = radius; }
        q.color = onHead && facesAway(p) ? (color & 0x00FFFFFFu) | 0x38000000u : color;
        list->addScreen(q);
    }

    void StyleEditor::draw(ui::DrawList* list, const StyleParts& parts) const {
        if (!view || !groom) { return; }
        constexpr uint32_t STEPS = 72;
        switch (mode) {
        case EditMode::NONE: return;
        case EditMode::TIES:
            if (tie < parts.ties.size()) {
                const HairTie& t = parts.ties[tie];
                for (uint32_t i = 1; i < 10; ++i) { dot(list, t.position + t.axis.normal() * (AXIS_LENGTH * float(i) / 10.0f), 1.5f, AXIS_COLOR, false); }
                const vec3 cap(t.region[1]);
                if (cap.length() > 1e-6f) {
                    const vec3 c = cap.normal(), u = c.cross(std::fabs(c.y) < 0.9f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f)).normal(), v = c.cross(u);
                    const float w = t.region[1].w / cap.length(), s = 1.0f - w * w, r = std::sqrt(s > 0.0f ? s : 0.0f);
                    for (uint32_t i = 0; i < STEPS; ++i) {
                        const float a = 6.2831853f * float(i) / float(STEPS);
                        dot(list, onSurface(c * w + (u * std::cos(a) + v * std::sin(a)) * r), 1.8f, GUIDE, true);
                    }
                }
            }
            break;
        case EditMode::PART: {
            const float r = std::sqrt(1.0f - parts.part * parts.part);
            for (uint32_t i = 0; i <= 24; ++i) {
                const float a = PART_LOW + (PART_HIGH - PART_LOW) * float(i) / 24.0f;
                dot(list, onSurface(vec3(parts.part, r * std::sin(a), r * std::cos(a))), 1.8f, GUIDE, true);
            }
            break;
        }
        case EditMode::HAIRLINE:
            // 끝선은 HairGroom::scalpHeight 가 0 이 되는 자리 — 보이는 두피와 같은 식.
            for (uint32_t i = 0; i < 2 * STEPS; ++i) {
                const float a = 6.2831853f * float(i) / float(2 * STEPS);
                const float h = -groom->scalpHeight(vec3(std::sin(a), 0.0f, std::cos(a))), s = 1.0f - h * h, r = std::sqrt(s > 0.0f ? s : 0.0f);
                dot(list, onSurface(vec3(std::sin(a) * r, h, std::cos(a) * r)), 1.8f, GUIDE, true);
            }
            break;
        default: YR_DEBUG_ALERT("StyleEditor: 모르는 모드", unsigned(mode)); return;
        }
        Handle found[MAX_HANDLES];
        const uint32_t n = handles(parts, found);
        for (uint32_t i = 0; i < n; ++i) {
            const Handle& h = found[i];
            const bool own = h.kind != Kind::TIE || h.index == tie, now = h.kind == held && h.index == heldIndex;
            const uint32_t color = h.kind == Kind::AXIS ? AXIS_COLOR : h.kind == Kind::CAP || h.kind == Kind::RIM ? GUIDE : own ? SELECTED : OTHER;
            const float size = (h.kind == Kind::TIE || h.kind == Kind::PART ? 7.0f : 5.0f) + (now ? 2.0f : 0.0f);
            dot(list, h.at, size + 1.5f, 0xE0101010u, h.onHead);
            dot(list, h.at, size, color, h.onHead);
        }
    }

    bool StyleEditor::find(const char* name, const StyleParts& parts, vec2* out) const {
        if (!view || !groom) { return false; }
        const char* const names[] = { "", "tie", "axis", "cap", "rim", "part", "line" };
        Handle list[MAX_HANDLES];
        const uint32_t n = handles(parts, list);
        for (uint32_t i = 0; i < n; ++i) {
            const Handle& h = list[i];
            const char* const kind = names[uint32_t(h.kind)];
            const size_t length = std::strlen(kind);
            if (std::strncmp(name, kind, length) != 0) { continue; }
            const uint32_t index = name[length] ? uint32_t(name[length] - '0') : h.kind == Kind::TIE ? tie : h.index;
            if (index != h.index || (h.kind == Kind::LINE && facesAway(h.at))) { continue; }
            return project(h.at, out, nullptr);
        }
        return false;
    }
}
