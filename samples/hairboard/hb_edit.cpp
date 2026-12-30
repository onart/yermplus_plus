#include "hb_edit.h"

#include "../../src/core/yr_log.h"

#include <cmath>
#include <cstring>

namespace yr::hb {
    namespace {
        constexpr float PICK_PIXELS = 14.0f;
        /// 심을 수 있는 만큼(HairBatch 의 가닥 상한과 파일의 상한 안).
        constexpr size_t MAX_STRANDS = 60000, MAX_PLANTS = 4096;
        constexpr uint32_t SELECTED = 0xFFFFC060u, OTHER = 0xFFE0E0E0u, GUIDE = 0xFF40C8FFu, AXIS_COLOR = 0xFF60E080u, FAINT = 0x90FFFFFFu;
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

    vec3 StyleEditor::directionAt(const vec2& cursor, bool* hitHead) const {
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
            if (hitHead) { *hitHead = inside > 0.0f; }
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
        case EditMode::PLANT: case EditMode::COMB: break;
        case EditMode::CLUMPS:
            for (uint32_t i = 0; i < uint32_t(picked.size()) && i < MAX_TIPS && curvesReady(); ++i) {
                const uint32_t clump = clumpOf(picked[i]);
                if (clump != NONE) { out[n++] = { Kind::TIP, clump, curveAt(clump, groom->clumpPlaces()[clump].end), false }; }
            }
            break;
        default: YR_DEBUG_ALERT("StyleEditor: 모르는 모드", unsigned(mode)); return 0;
        }
        return n;
    }

    bool StyleEditor::press(const vec2& cursor, const StyleParts& parts, bool add) {
        held = Kind::NONE;
        if (!view || !groom) { return false; }
        if (mode == EditMode::COMB) {
            const uint32_t clump = parts.planted ? clumpUnder(cursor) : NONE;
            if (clump == NONE) { return false; }
            const vec3 d = groom->clumpPlaces()[clump].direction;
            uint32_t own = NONE;
            for (uint32_t i = 0; i < uint32_t(picked.size()); ++i) { if ((picked[i] - d).length() < 1e-4f) { own = i; } }
            if (own == NONE) {
                if (!add) { picked.clear(); }
                if (picked.size() >= MAX_TIPS) { return false; }
                picked.pushBack(d);
                own = uint32_t(picked.size()) - 1;
            }
            held = Kind::COMB;
            heldIndex = own;
            heldFrom = cursor;
            combing = false;
            return true;
        }
        Handle list[MAX_HANDLES];
        const uint32_t n = handles(parts, list);
        float best = PICK_PIXELS * scale;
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
            heldRise = groom->headDepth(parts.ties[tie].position);
            heldFar = facesAway(parts.ties[tie].position);
            if (mirror) { heldPartner = partnerOf(parts, tie); }
        }
        if (held == Kind::TIP) {
            // 끄는 동안 머리는 다시 길러지고 움직이므로, 잡은 때의 곡선 위에서 잼.
            const HairClump& place = groom->clumpPlaces()[heldIndex];
            const float from = place.region > 0 && place.region <= HairGroom::MAX_TIES ? float(HairGroom::TIE_NODE) : 0.0f;
            constexpr uint32_t STEPS = 32;
            heldCurve.clear();
            heldAlong.clear();
            for (uint32_t i = 0; i <= STEPS; ++i) {
                const vec3 p = curveAt(heldIndex, from + (place.end - from) * float(i) / float(STEPS));
                heldAlong.pushBack(i > 0 ? heldAlong[i - 1] + (p - heldCurve[i - 1]).length() : 0.0f);
                heldCurve.pushBack(p);
            }
            heldEnd = heldAlong[STEPS];
            if (!(heldEnd > 1e-4f)) { held = Kind::NONE; return false; }
            heldLength = place.length;
            const vec3 onward = (heldCurve[STEPS] - heldCurve[STEPS - 2]).normal();
            const float most = heldEnd * HairCut::LONGEST / heldLength;
            for (uint32_t i = 1; i <= STEPS; ++i) {
                const float more = (most - heldEnd) * float(i) / float(STEPS);
                heldCurve.pushBack(heldCurve[STEPS] + onward * more);
                heldAlong.pushBack(heldEnd + more);
            }
            Array<uint32_t> list;
            targets(&list);
            heldTargets.clear();
            heldLengths.clear();
            for (uint32_t i : list) { heldTargets.pushBack(groom->clumpPlaces()[i].direction); heldLengths.pushBack(groom->clumpPlaces()[i].length); }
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
                // 잡은 깊이에서 화면과 나란히. 묶음은 머리 앞을 지나는 동안 잡은 높이로 겉면을 타고 감(나란히만 가면 머릿속으로 파고듦).
                const float x = (at.x / width * 2.0f - 1.0f - view->shiftX) * view->tanX, y = (1.0f - at.y / height * 2.0f - view->shiftY) * view->tanY;
                vec3 p = headRotation.conjugate().rotate(view->eye + (view->forward + view->right * x + view->up * y) * heldDepth - headPosition);
                if (held == Kind::TIE && !middle) {
                    const quat back = headRotation.conjugate();
                    const vec3 from = back.rotate(view->eye - headPosition), ray = p - from, r = groom->headRadii;
                    const vec3 o(from.x / r.x, from.y / r.y, from.z / r.z), d(ray.x / r.x, ray.y / r.y, ray.z / r.z);
                    const float a = d.dot(d), b = o.dot(d);
                    vec3 on = p;
                    bool hit = true;
                    for (uint32_t i = 0; i < 6 && hit; ++i) {
                        const float ratio = groom->headRatio(vec3(on.x / r.x, on.y / r.y, on.z / r.z)) * heldRise, inside = b * b - a * (o.dot(o) - ratio * ratio);
                        hit = inside > 0.0f;
                        if (hit) { on = from + ray * ((-b + (heldFar ? 1.0f : -1.0f) * std::sqrt(inside)) / a); }
                    }
                    if (hit) {
                        p = on;
                        heldDepth = headRotation.rotate(p - from).dot(view->forward);   // 머리를 벗어나면 그 깊이에서 이어서
                    }
                }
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
        case Kind::TIP: {
            // 잡은 곡선에서 커서에 가장 가까운 자리까지가 새 길이.
            float best = 1.0e12f, along = heldEnd;
            vec2 a;
            bool seen = false;
            for (uint32_t i = 0; i < uint32_t(heldCurve.size()); ++i) {
                vec2 b;
                if (!project(heldCurve[i], &b, nullptr)) { seen = false; continue; }
                if (seen) {
                    const vec2 d = b - a;
                    const float l = d.dot(d);
                    float t = l > 1e-6f ? (at - a).dot(d) / l : 0.0f;
                    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
                    const float far = (a + d * t - at).length();
                    if (far < best) { best = far; along = heldAlong[i - 1] + (heldAlong[i] - heldAlong[i - 1]) * t; }
                }
                a = b;
                seen = true;
            }
            const float times = along / heldEnd;
            bool changed = false;
            for (uint32_t i = 0; i < uint32_t(heldTargets.size()); ++i) {
                const uint32_t clump = clumpOf(heldTargets[i]);
                if (clump != NONE) { changed = cut(parts, clump, heldLengths[i] * times) || changed; }
            }
            return changed;
        }
        case Kind::COMB: {
            if (!combing && (cursor - heldFrom).length() < 6.0f * scale) { return false; }
            combing = true;
            if (heldIndex >= picked.size()) { held = Kind::NONE; return false; }
            const vec3 root = picked[heldIndex], to = directionAt(cursor);
            const float g = root.dot(to), angle = std::acos(g < -1.0f ? -1.0f : g > 1.0f ? 1.0f : g);
            const vec3 along = to - root * g;
            // 뿌리에 갖다 놓으면 푼 것.
            const bool loose = angle < 0.06f || along.length() < 1e-4f;
            const vec3 comb = loose ? vec3(0.0f, 0.0f, 0.0f) : along.normal() * (angle > HairPlant::FARTHEST ? HairPlant::FARTHEST - 1e-3f : angle);
            bool changed = false;
            Array<vec3> done;
            for (uint32_t pass = 0; pass < (mirror ? 2u : 1u); ++pass) {
                for (const vec3& p : picked) {
                    uint32_t clump = clumpOf(p);
                    if (clump != NONE && pass) { clump = oppositeOf(clump); }
                    if (clump == NONE) { continue; }
                    const vec3 d = groom->clumpPlaces()[clump].direction;
                    bool fresh = true;
                    for (const vec3& had : done) { fresh = fresh && (had - d).length() >= 1e-4f; }
                    const uint32_t plant = plantOf(*parts, d);
                    if (!fresh || plant == NONE) { continue; }
                    done.pushBack(d);
                    // 함께 고른 것은 같은 쪽으로 같은 거리, 저마다의 두피 면에서.
                    vec3 own = pass ? vec3(-comb.x, comb.y, comb.z) : comb;
                    own = own - d * own.dot(d);
                    if (!loose && own.length() < 0.05f) { continue; }
                    if (!loose) { own = own.normal() * comb.length(); }
                    HairPlant& target = parts->plants[plant];
                    changed = changed || (target.comb - own).length() > 1e-4f;
                    target.comb = own;
                }
            }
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

    vec3 StyleEditor::curveAt(uint32_t i, float t) const {
        const uint32_t k = t < float(HairGuide::SEGMENTS) ? uint32_t(t) : HairGuide::SEGMENTS - 1;
        const vec4* const c = curves + size_t(i) * HairBatch::CLUMP_POINTS + k;
        const float f = t - float(k);
        return vec3(c[0]) * (1.0f - f) + vec3(c[1]) * f;
    }

    uint32_t StyleEditor::clumpUnder(const vec2& cursor) const {
        if (!view || !curvesReady()) { return NONE; }
        const Array<HairClump>& places = groom->clumpPlaces();
        const vec3 eye = headRotation.conjugate().rotate(view->eye - headPosition), r = groom->headRadii;
        const vec3 o(eye.x / r.x, eye.y / r.y, eye.z / r.z);
        // 굵기 안에 든 것 가운데 가장 앞의 것. 없으면(다발 사이의 틈) 굵기의 세 배 안에서 가장 가까운 것.
        uint32_t best = NONE, beside = NONE;
        float nearest = 1.0e12f, closest = 3.0f;
        for (uint32_t i = 0; i < uint32_t(places.size()); ++i) {
            vec2 a;
            float before = 0.0f;
            bool seen = false;
            for (uint32_t k = 0; float(k) < places[i].end + 1.0f && k <= HairGuide::SEGMENTS; ++k) {
                const float t = float(k) < places[i].end ? float(k) : places[i].end;
                const vec3 p = curveAt(i, t);
                vec2 b;
                float depth = 0.0f;
                if (!project(p, &b, &depth)) { seen = false; continue; }
                if (seen) {
                    const vec2 d = b - a;
                    const float l = d.dot(d);
                    float f = l > 1e-6f ? (cursor - a).dot(d) / l : 0.0f;
                    f = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
                    // 다발의 굵기(그 마디의 가닥들이 벌어진 반지름)만큼, 너무 가늘면 몇 픽셀.
                    const float pixels = curves[(size_t(curveClumps) + i) * HairBatch::CLUMP_POINTS + k].x * 0.8f * height / (2.0f * view->tanY * depth);
                    const float reach = pixels < 5.0f * scale ? 5.0f * scale : pixels, far = (a + d * f - cursor).length() / reach, z = before + (depth - before) * f + 0.15f * far;
                    if (far < 1.0f ? z < nearest : best == NONE && far < closest) {
                        // 머리에 가려졌는가: 눈에서 그 자리까지의 선이 겉면보다 조금 안쪽의 타원체를 지나는가.
                        const vec3 q(p.x / r.x, p.y / r.y, p.z / r.z), ray = q - o;
                        const float A = ray.dot(ray), B = o.dot(ray), C = o.dot(o) - 0.85f, inside = B * B - A * C;
                        const float hit = inside > 0.0f ? (-B - std::sqrt(inside)) / A : 2.0f;
                        if (hit < 0.0f || hit > 0.97f) {
                            if (far < 1.0f) { nearest = z; best = i; }
                            else { closest = far; beside = i; }
                        }
                    }
                }
                a = b;
                before = depth;
                seen = true;
            }
        }
        return best != NONE ? best : beside;
    }

    uint32_t StyleEditor::clumpOf(const vec3& d) const {
        const Array<HairClump>& places = groom->clumpPlaces();
        for (uint32_t i = 0; i < uint32_t(places.size()); ++i) { if ((places[i].direction - d).length() < 1e-4f) { return i; } }
        return NONE;
    }

    uint32_t StyleEditor::oppositeOf(uint32_t clump) const {
        const Array<HairClump>& places = groom->clumpPlaces();
        vec3 d = places[clump].direction;
        if (std::fabs(d.x) < 0.04f) { return NONE; }
        d.x = -d.x;
        uint32_t best = NONE;
        float nearest = std::cos(groom->planted ? 0.02f : 0.3f);   // 심은 것은 같이 심은 짝만
        for (uint32_t i = 0; i < uint32_t(places.size()); ++i) {
            const float g = d.dot(places[i].direction);
            if (i != clump && g > nearest && (places[i].region == HairGroom::BANGS) == (places[clump].region == HairGroom::BANGS)) { nearest = g; best = i; }
        }
        return best;
    }

    void StyleEditor::targets(Array<uint32_t>* out) const {
        out->clear();
        for (uint32_t pass = 0; pass < (mirror ? 2u : 1u); ++pass) {
            for (const vec3& d : picked) {
                const uint32_t own = clumpOf(d), i = own == NONE || pass == 0 ? own : oppositeOf(own);
                bool fresh = i != NONE;
                for (uint32_t had : *out) { fresh = fresh && had != i; }
                if (fresh) { out->pushBack(i); }
            }
        }
    }

    bool StyleEditor::cut(StyleParts* parts, uint32_t clump, float length) const {
        const Array<HairClump>& places = groom->clumpPlaces();
        length = length < HairCut::SHORTEST ? HairCut::SHORTEST : length > HairCut::LONGEST ? HairCut::LONGEST : length;
        if (std::fabs(length - 1.0f) < 0.02f) { length = 1.0f; }
        if (parts->planted) {
            for (HairPlant& p : parts->plants) {
                if ((p.direction - places[clump].direction).length() >= 1e-4f) { continue; }
                const bool changed = p.length != length;
                p.length = length;
                return changed;
            }
            return false;
        }
        // 그 다발에 걸리던 것은 모두 걷어 냄(다발 수를 바꾸면 방향이 꼭 맞지 않을 수 있음).
        Array<HairCut> kept;
        bool had = false, same = false;
        for (const HairCut& c : parts->cuts) {
            uint32_t own = NONE;
            float nearest = -2.0f;
            const uint32_t region = groom->regionOf(c.direction);
            for (uint32_t i = 0; i < uint32_t(places.size()); ++i) {
                const float g = places[i].region == region ? c.direction.dot(places[i].direction) : -2.0f;
                if (g > nearest) { nearest = g; own = i; }
            }
            if (own != clump) { kept.pushBack(c); continue; }
            had = true;
            same = c.length == length;
        }
        if (same || (!had && length == 1.0f)) { return false; }
        if (length != 1.0f) {
            HairCut c;
            c.direction = places[clump].direction;
            c.length = length;
            kept.pushBack(c);
        }
        parts->cuts = std::move(kept);
        return true;
    }

    void StyleEditor::pick(const vec2& cursor, bool add) {
        const uint32_t clump = clumpUnder(cursor);
        if (!add) { picked.clear(); }
        if (clump == NONE) { return; }
        const vec3 d = groom->clumpPlaces()[clump].direction;
        for (size_t i = 0; i < picked.size(); ++i) {
            if ((picked[i] - d).length() < 1e-4f) { picked.erase(picked.begin() + i); return; }
        }
        if (picked.size() < MAX_TIPS) { picked.pushBack(d); }
    }

    bool StyleEditor::setLength(StyleParts* parts, float length) {
        if (!groom) { return false; }
        Array<uint32_t> list;
        targets(&list);
        bool changed = false;
        for (uint32_t i : list) { changed = cut(parts, i, length) || changed; }
        return changed;
    }

    bool StyleEditor::setForm(StyleParts* parts, HairPlant::Form form) {
        if (!groom || !parts->planted) { return false; }
        Array<uint32_t> list;
        targets(&list);
        bool changed = false;
        for (HairPlant& p : parts->plants) {
            for (uint32_t i : list) {
                if (p.form == form || (p.direction - groom->clumpPlaces()[i].direction).length() >= 1e-4f) { continue; }
                p.form = form;
                changed = true;
            }
        }
        return changed;
    }

    uint32_t StyleEditor::plantOf(const StyleParts& parts, const vec3& d) {
        for (uint32_t i = 0; i < uint32_t(parts.plants.size()); ++i) { if ((parts.plants[i].direction - d).length() < 1e-4f) { return i; } }
        return NONE;
    }

    bool StyleEditor::clearComb(StyleParts* parts) const {
        if (!groom || !parts->planted) { return false; }
        Array<uint32_t> list;
        targets(&list);
        bool changed = false;
        for (uint32_t i : list) {
            const uint32_t plant = plantOf(*parts, groom->clumpPlaces()[i].direction);
            if (plant == NONE || !(parts->plants[plant].comb.length() > 0.0f)) { continue; }
            parts->plants[plant].comb = vec3(0.0f, 0.0f, 0.0f);
            changed = true;
        }
        return changed;
    }

    HairPlant::Form StyleEditor::shownForm() const {
        const uint32_t i = (mode == EditMode::CLUMPS || mode == EditMode::COMB) && groom && !picked.empty() ? clumpOf(picked[0]) : NONE;
        return i == NONE ? brush.form : groom->clumpPlaces()[i].form;
    }

    uint32_t StyleEditor::removePicked(StyleParts* parts) {
        if (!groom || !parts->planted) { return 0; }
        Array<uint32_t> list;
        targets(&list);
        Array<HairPlant> kept;
        for (const HairPlant& p : parts->plants) {
            bool gone = false;
            for (uint32_t i : list) { gone = gone || (p.direction - groom->clumpPlaces()[i].direction).length() < 1e-4f; }
            if (!gone) { kept.pushBack(p); }
        }
        const uint32_t removed = uint32_t(parts->plants.size() - kept.size());
        parts->plants = std::move(kept);
        picked.clear();
        return removed;
    }

    StyleEditor::Planting StyleEditor::plant(const vec2& cursor, StyleParts* parts, bool begin) {
        if (!view || !groom || !parts->planted) { return Planting::MISSED; }
        bool hit = false;
        vec3 d = directionAt(cursor, &hit);
        if (!hit || groom->scalpHeight(d) <= 0.0f) { return Planting::MISSED; }
        if (!begin && (d - lastPlant).length() < brush.radius * 1.5f) { return Planting::WAITING; }
        lastPlant = d;
        // 한가운데 가까이는 둘로 겹치지 않게 가운데에 하나.
        const bool middle = mirror && std::fabs(d.x) < brush.radius * 0.4f;
        if (middle) { d.x = 0.0f; d = d.normal(); }
        const uint32_t count = mirror && !middle ? 2 : 1;
        size_t strands = size_t(brush.strands) * count;
        for (const HairPlant& p : parts->plants) {
            strands += p.strands;
            // 같은 자리의 둘은 가려서 고를 수 없음.
            if ((p.direction - d).length() < HairPlant::SMALLEST) { return Planting::WAITING; }
        }
        if (strands > MAX_STRANDS || parts->plants.size() + count > MAX_PLANTS) { return Planting::FULL; }
        for (uint32_t i = 0; i < count; ++i) {
            HairPlant p = brush;
            p.direction = i ? vec3(-d.x, d.y, d.z) : d;
            parts->plants.pushBack(p);
        }
        return Planting::PLANTED;
    }

    float StyleEditor::pickedLength() const {
        const uint32_t i = groom && !picked.empty() ? clumpOf(picked[0]) : NONE;
        return i == NONE ? 0.0f : groom->clumpPlaces()[i].length;
    }

    void StyleEditor::drawClump(ui::DrawList* list, uint32_t clump, float radius, uint32_t color) const {
        const float end = groom->clumpPlaces()[clump].end;
        constexpr uint32_t DOTS = 40;
        for (uint32_t i = 0; i <= DOTS; ++i) { dot(list, curveAt(clump, end * float(i) / float(DOTS)), radius, color, false); }
    }

    void StyleEditor::dot(ui::DrawList* list, const vec3& p, float radius, uint32_t color, bool onHead) const {
        vec2 at;
        if (!project(p, &at, nullptr)) { return; }
        radius *= scale;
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
        case EditMode::PLANT: {
            // 심길 구역.
            bool hit = false;
            vec3 c = directionAt(hover, &hit);
            if (!hit || !parts.planted || groom->scalpHeight(c) <= 0.0f) { return; }
            const bool middle = mirror && std::fabs(c.x) < brush.radius * 0.4f;
            if (middle) { c.x = 0.0f; c = c.normal(); }
            for (uint32_t side = 0; side < (mirror && !middle ? 2u : 1u); ++side) {
                if (side) { c.x = -c.x; }
                const vec3 u = c.cross(std::fabs(c.y) < 0.9f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f)).normal(), v = c.cross(u);
                for (uint32_t i = 0; i < 40; ++i) {
                    const float a = 6.2831853f * float(i) / 40.0f;
                    dot(list, onSurface(c * std::cos(brush.radius) + (u * std::cos(a) + v * std::sin(a)) * std::sin(brush.radius)), 1.8f, side ? GUIDE : SELECTED, true);
                }
                dot(list, onSurface(c), 3.0f, side ? GUIDE : SELECTED, true);
            }
            return;
        }
        case EditMode::CLUMPS: case EditMode::COMB: {
            if (!curvesReady()) { return; }
            const uint32_t under = held == Kind::NONE ? clumpUnder(hover) : NONE;
            if (under != NONE) { drawClump(list, under, 1.6f, FAINT); }
            Array<uint32_t> own;
            targets(&own);
            for (uint32_t i : own) {
                bool direct = false;
                for (const vec3& d : picked) { direct = direct || (groom->clumpPlaces()[i].direction - d).length() < 1e-4f; }
                if (mode == EditMode::CLUMPS) { drawClump(list, i, direct ? 2.4f : 1.6f, direct ? SELECTED : GUIDE); continue; }
                // 빗기: 뿌리와, 빗은 쪽으로 빗은 거리까지.
                const vec3 d = groom->clumpPlaces()[i].direction;
                const uint32_t plant = plantOf(parts, d);
                const vec3 comb = plant == NONE ? vec3(0.0f, 0.0f, 0.0f) : parts.plants[plant].comb;
                const float far = comb.length();
                if (far < HairPlant::FAINTEST) { drawClump(list, i, direct ? 2.0f : 1.4f, direct ? SELECTED : GUIDE); }
                else {
                    const vec3 along = comb.normal();
                    const uint32_t dots = 4 + uint32_t(far * 16.0f);
                    for (uint32_t k = 1; k < dots; ++k) {
                        const float a = far * float(k) / float(dots);
                        dot(list, onSurface(d * std::cos(a) + along * std::sin(a)) * 1.03f, 2.2f, direct ? SELECTED : GUIDE, true);
                    }
                    const vec3 end = onSurface(d * std::cos(far) + along * std::sin(far)) * 1.03f;
                    dot(list, end, 7.5f, 0xE0101010u, true);
                    dot(list, end, 6.0f, direct ? SELECTED : GUIDE, true);
                }
                dot(list, onSurface(d) * 1.03f, 4.0f, OTHER, true);
            }
            break;
        }
        default: YR_DEBUG_ALERT("StyleEditor: 모르는 모드", unsigned(mode)); return;
        }
        Handle found[MAX_HANDLES];
        const uint32_t n = handles(parts, found);
        for (uint32_t i = 0; i < n; ++i) {
            const Handle& h = found[i];
            const bool own = h.kind != Kind::TIE || h.index == tie, now = h.kind == held && h.index == heldIndex;
            const uint32_t color = h.kind == Kind::AXIS ? AXIS_COLOR : h.kind == Kind::CAP || h.kind == Kind::RIM ? GUIDE : own ? SELECTED : OTHER;
            const float size = (h.kind == Kind::TIE || h.kind == Kind::PART || h.kind == Kind::TIP ? 7.0f : 5.0f) + (now ? 2.0f : 0.0f);
            dot(list, h.at, size + 1.5f, 0xE0101010u, h.onHead);
            dot(list, h.at, size, color, h.onHead);
        }
    }

    bool StyleEditor::find(const char* name, const StyleParts& parts, vec2* out) const {
        if (!view || !groom) { return false; }
        const char* const names[] = { "", "tie", "axis", "cap", "rim", "part", "line", "tip", "comb" };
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
