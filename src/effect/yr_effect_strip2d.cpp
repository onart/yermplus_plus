// 이펙트의 띠(spec-68 FX2a)와 빔(FX2c). 뜻은 yr_effect_strip2d.h 머리 주석.
#include "yr_effect_strip2d.h"
#include "../core/yr_algorithm.h"
#include "../core/yr_gfx.h"
#include "../scene/yr_sprite_sheet.h"

#include <cmath>
#include <cstring>

namespace yr {

    void EffectStripBatch2D::append(const EffectStripDraw2D& draw, const vec4& cell, bool edged, uint8_t random, const uint16_t* scroll) {
        constexpr float SAME = 1e-3f;   // px. 이보다 가까운 이웃은 한 점
        const auto gap = [edged](const Point& a, const Point& b) {   // 제자리에서 휘두르는 칼은 끝이 움직인 거리로
            const vec2 d = b.position - a.position, h = b.half - a.half;
            return std::sqrt(d.x * d.x + d.y * d.y) + (edged ? std::sqrt(h.x * h.x + h.y * h.y) : 0.0f);
        };

        // 1. 같은 자리의 이웃을 하나로(뒤의 것을 남겨 머리가 지금 자리에 옴).
        size_t n = 0;
        for (size_t i = 0; i < points.size(); ++i) {
            if (n && gap(points[n - 1], points[i]) < SAME) { --n; }
            points[n++] = points[i];
        }
        points.resize(n);
        if (n < 2) { return; }

        // 2. 점 사이를 나눔. 기울기는 앞뒤 간격으로 가중한 것(간격이 매개변수인 에르미트).
        curve.clear();
        for (size_t i = 0; i + 1 < n; ++i) {
            const Point& a = points[i];
            const Point& b = points[i + 1];
            curve.pushBack(a);
            if (draw.smooth < 2) { continue; }
            const float d = gap(a, b);
            const float before = i ? gap(points[i - 1], a) : 0.0f, after = i + 2 < n ? gap(b, points[i + 2]) : 0.0f;
            const auto slope = [](const vec2& p0, const vec2& p1, const vec2& p2, float d0, float d1) {   // p1 에서의 기울기
                if (d0 <= 0.0f) { return (p2 - p1) * (1.0f / d1); }
                if (d1 <= 0.0f) { return (p1 - p0) * (1.0f / d0); }
                return ((p1 - p0) * (d1 / d0) + (p2 - p1) * (d0 / d1)) * (1.0f / (d0 + d1));
            };
            const Point& p0 = points[i ? i - 1 : i];
            const Point& p3 = points[i + 2 < n ? i + 2 : i + 1];
            const vec2 ma = slope(p0.position, a.position, b.position, before, d) * d, mb = slope(a.position, b.position, p3.position, d, after) * d;
            const vec2 ha = slope(p0.half, a.half, b.half, before, d) * d, hb = slope(a.half, b.half, p3.half, d, after) * d;
            for (uint32_t k = 1; k < draw.smooth; ++k) {
                const float t = float(k) / float(draw.smooth), t2 = t * t, t3 = t2 * t;
                const float c0 = 2.0f * t3 - 3.0f * t2 + 1.0f, c1 = t3 - 2.0f * t2 + t, c2 = 3.0f * t2 - 2.0f * t3, c3 = t3 - t2;
                Point p;
                p.position = a.position * c0 + ma * c1 + b.position * c2 + mb * c3;
                p.half = edged ? a.half * c0 + ha * c1 + b.half * c2 + hb * c3 : vec2(0, 0);
                p.width = a.width + (b.width - a.width) * t;
                p.path = a.path + (b.path - a.path) * t;
                for (uint32_t c = 0; c < 6; ++c) { p.value[c] = a.value[c] + (b.value[c] - a.value[c]) * t; }
                curve.pushBack(p);
            }
        }
        curve.pushBack(points[n - 1]);
        const size_t count = curve.size();

        // 3. 점마다 위 끝까지의 벡터. 리본은 앞뒤 방향의 이등분선으로, 이음 길이는 MITER 배까지.
        const auto normal = [](const Point& a, const Point& b, vec2* out) {   // 진행 방향의 위쪽(y 아래)
            const vec2 d = b.position - a.position;
            const float length = std::sqrt(d.x * d.x + d.y * d.y);
            if (!(length > 1e-6f)) { return false; }
            *out = vec2(d.y, -d.x) * (1.0f / length);
            return true;
        };
        vec2 previous(0, -1);
        if (!edged) { for (size_t i = 0; i + 1 < count && !normal(curve[i], curve[i + 1], &previous); ++i) {} }
        for (size_t i = 0; i < count; ++i) {
            Point& p = curve[i];
            if (edged) {
                p.half = p.half * p.width;
                continue;
            }
            vec2 next = previous;
            if (i + 1 < count) { normal(p, curve[i + 1], &next); }
            const vec2 sum = previous + next;
            const float square = sum.x * sum.x + sum.y * sum.y;   // 4·cos²(꺾인 각 / 2)
            // 거의 되돌아가면 이등분선이 없으므로 앞 구간의 것.
            const vec2 bisector = square > 1e-4f ? sum * yr::min(2.0f / square, MITER / std::sqrt(square)) : previous;
            p.half = bisector * (p.width * 0.5f);
            previous = next;
        }

        // 4. 구간마다 인스턴스. 되풀이는 컷 경계에서 나눕니다.
        const float first = curve[0].path, length = curve[count - 1].path - first;
        const bool tiled = draw.tile > 0.0f && length > 0.0f && length / draw.tile <= float(MAX_TILES);
        float total = 0.0f;   // 늘이기: 지금 모습의 길이로
        if (!tiled) { for (size_t i = 0; i + 1 < count; ++i) { total += gap(curve[i], curve[i + 1]); } }
        const float shift = tiled ? std::floor(first / draw.tile) : 0.0f;
        float widest = 0.0f;
        for (const Point& p : curve) { widest = yr::max(widest, edged ? std::sqrt(p.half.x * p.half.x + p.half.y * p.half.y) : p.width); }
        if (!(widest > 0.0f)) { return; }

        struct Edge {
            float corner[4];
            float along, width, path;
            float value[6];
        };
        const auto edgeOf = [&](const Point& p, float along) {
            Edge e;
            const float corner[4] = { p.position.x + p.half.x, p.position.y + p.half.y, p.position.x - p.half.x, p.position.y - p.half.y };
            std::memcpy(e.corner, corner, sizeof(corner));
            e.along = along;
            e.width = edged ? 2.0f * std::sqrt(p.half.x * p.half.x + p.half.y * p.half.y) : p.width;
            e.path = p.path;
            std::memcpy(e.value, p.value, sizeof(e.value));
            return e;
        };
        const auto between = [](const Edge& a, const Edge& b, float t) {
            Edge e;
            for (uint32_t c = 0; c < 4; ++c) { e.corner[c] = a.corner[c] + (b.corner[c] - a.corner[c]) * t; }
            e.along = a.along + (b.along - a.along) * t;
            e.width = a.width + (b.width - a.width) * t;
            e.path = a.path + (b.path - a.path) * t;
            for (uint32_t c = 0; c < 6; ++c) { e.value[c] = a.value[c] + (b.value[c] - a.value[c]) * t; }
            return e;
        };
        const auto emit = [&](const Edge& a, const Edge& b, float base) {
            const size_t at = staging.size();
            staging.resize(at + INSTANCE_STRIDE);
            uint8_t* out = staging.data() + at;
            const float span[4] = { clamp(a.along - base, 0.0f, 1.0f), clamp(b.along - base, 0.0f, 1.0f), a.width, b.width };
            std::memcpy(out, a.corner, 16);
            std::memcpy(out + 16, b.corner, 16);
            std::memcpy(out + 32, &cell, 16);
            std::memcpy(out + 48, span, 16);
            const float path[2] = { a.path, b.path };
            std::memcpy(out + 80, path, 8);
            std::memcpy(out + 88, scroll, 8);
            for (uint32_t k = 0; k < 2; ++k) {
                const Edge& e = k ? b : a;
                for (uint32_t c = 0; c < 4; ++c) { out[64 + k * 4 + c] = uint8_t(clamp(e.value[c], 0.0f, 1.0f) * 255.0f + 0.5f); }
                for (uint32_t c = 0; c < 2; ++c) { out[72 + k * 4 + c] = uint8_t(clamp(e.value[4 + c], 0.0f, 1.0f) * 255.0f + 0.5f); }
                out[72 + k * 4 + 2] = 0;
                out[72 + k * 4 + 3] = random;
                for (uint32_t c = 0; c < 4; c += 2) {
                    building.min.x = yr::min(building.min.x, e.corner[c]); building.min.y = yr::min(building.min.y, e.corner[c + 1]);
                    building.max.x = yr::max(building.max.x, e.corner[c]); building.max.y = yr::max(building.max.y, e.corner[c + 1]);
                }
            }
        };
        float walked = 0.0f;
        Edge from = edgeOf(curve[0], tiled ? first / draw.tile - shift : 0.0f);
        for (size_t i = 1; i < count; ++i) {
            if (!tiled) { walked += gap(curve[i - 1], curve[i]); }
            const Edge to = edgeOf(curve[i], tiled ? curve[i].path / draw.tile - shift : i + 1 == count ? 1.0f : walked / total);
            float base = tiled ? std::floor(from.along) : 0.0f;
            if (tiled) {
                const Edge start = from;
                while (to.along > base + 1.0f) {
                    Edge cut = between(start, to, (base + 1.0f - start.along) / (to.along - start.along));
                    cut.along = base + 1.0f;
                    emit(from, cut, base);
                    from = cut;
                    base += 1.0f;
                }
            }
            emit(from, to, base);
            from = to;
        }
    }

    bool EffectStripBatch2D::update(const EffectPlayer& player, uint32_t emitter, const EffectStripDraw2D& draw) {
        // 1. 인자.
        if (emitter >= player.emitterCount()) { YR_DEBUG_ALERT("EffectStripBatch2D::update: 없는 이미터", emitter); return false; }
        const EffectParticles& p = player.particles(emitter);
        if (!draw.beam && !p.hasStrip()) { YR_DEBUG_ALERT("EffectStripBatch2D::update: 띠가 아닌 이미터(EffectEmission::strip)", emitter); return false; }
        vec4 cell(0, 0, 1, 1);
        if (draw.sheet) {
            const Array<SpriteSheet::Entry>& all = draw.sheet->sprites();
            if (!draw.sheet->texture()) { YR_DEBUG_ALERT("EffectStripBatch2D::update: 텍스처를 묶지 않은 시트"); return false; }
            if (draw.sprite >= all.size()) { YR_DEBUG_ALERT("EffectStripBatch2D::update: 시트 밖의 컷", draw.sprite); return false; }
            cell = all[draw.sprite].uv;
        }
        if (draw.smooth < 1 || draw.smooth > EffectStripDraw2D::MAX_SMOOTH || !std::isfinite(draw.tile + draw.scrollRate.x + draw.scrollRate.y + draw.scrollRate.z + draw.scrollRate.w) || draw.tile < 0.0f) {
            YR_DEBUG_ALERT("EffectStripBatch2D::update: smooth·tile·무늬 속도가 맞지 않음", draw.smooth);
            return false;
        }

        if (draw.beam && (draw.points < 2 || draw.points > EffectStripDraw2D::MAX_POINTS || !(draw.jitter >= 0.0f) || !(draw.widthJitter >= 0.0f && draw.widthJitter <= 1.0f) || !std::isfinite(draw.jitter + draw.end.x + draw.end.y + draw.end.z))) {
            YR_DEBUG_ALERT("EffectStripBatch2D::update: 빔의 칸이 맞지 않음", draw.points);
            return false;
        }

        // 2. 띠마다 점을 모아 구간으로.
        const EffectEmitter& e = player.effect()->emitters()[emitter];
        const bool local = e.space == EffectSpace::LOCAL;
        const vec3& ax = player.axisX();
        const vec3& ay = player.axisY();
        const vec3& az = player.axisZ();
        const vec3& pose = player.position();
        const auto place = [&](const vec3& v, bool turn, const vec3& origin) {   // 이미터 좌표 → 그리는 좌표
            return turn ? vec2(origin.x + ax.x * v.x + ay.x * v.y + az.x * v.z, origin.y + ax.y * v.x + ay.y * v.y + az.y * v.z) : vec2(v.x, v.y);
        };
        const float* px = p.column(EffectColumn::POSITION_X);
        const float* py = p.column(EffectColumn::POSITION_Y);
        const float* pz = p.column(EffectColumn::POSITION_Z);
        const float* ex = p.column(EffectColumn::EDGE_X);
        const float* ey = p.column(EffectColumn::EDGE_Y);
        const float* ez = p.column(EffectColumn::EDGE_Z);
        const float* size = p.column(EffectColumn::SIZE_Y);
        const float* path = p.column(EffectColumn::PATH);
        const float* strip = p.column(EffectColumn::STRIP);
        const float* value[6] = { p.column(EffectColumn::COLOR_R), p.column(EffectColumn::COLOR_G), p.column(EffectColumn::COLOR_B),
                                  p.column(EffectColumn::COLOR_A), p.column(EffectColumn::ADDITIVE), p.column(EffectColumn::DISSOLVE) };
        const uint32_t count = p.count();
        // 띠의 점은 나이가 저마다라 재생 시각 하나로 흐름.
        const vec4 offset = EffectScroll2D::offset(draw.scrollRate, player.time());
        const uint16_t scroll[4] = { uint16_t(offset.x * 65535.0f + 0.5f), uint16_t(offset.y * 65535.0f + 0.5f), uint16_t(offset.z * 65535.0f + 0.5f), uint16_t(offset.w * 65535.0f + 0.5f) };
        staging.clear();
        points.clear();
        building = AABB2D();
        const uint32_t spans = draw.beam && (draw.jitter > 0.0f || draw.widthJitter > 0.0f) ? draw.points - 1 : 1;
        if (draw.beam) {   // 파티클마다 띠 하나
            EffectStripDraw2D straight = draw;
            if (spans == 1) { straight.smooth = 1; }
            const uint32_t clock = player.clock(emitter);
            const vec2 to = player.hasTarget() ? vec2(player.targetPosition().x, player.targetPosition().y) : place(draw.end, true, pose);
            for (uint32_t i = 0; i < count; ++i) {
                const vec2 from = place(vec3(px[i], py[i], pz[i]), local, pose), d = to - from;
                const float length = std::sqrt(d.x * d.x + d.y * d.y);
                if (!std::isfinite(length + size[i])) { YR_DEBUG_ALERT("EffectStripBatch2D::update: 유한하지 않은 값", i); return false; }
                if (!(length > 0.0f)) { continue; }
                const vec2 side = vec2(d.y, -d.x) * (1.0f / length);
                // 흔들림: 성긴 굽이(마디 COARSE 개)와 점마다의 떨림을 더해 [-1, 1].
                constexpr uint32_t COARSE = 5;
                const uint64_t shape = draw.jitterNs ? uint64_t(clock - p.birth()[i]) * 1000 / draw.jitterNs : 0;
                Rng random = player.particleRandom(emitter, p.ordinal()[i]).split(shape);
                Rng widths = random.split(0);   // 굵기를 켜도 굽이는 그대로
                const auto wobble = [&random]() { return float(random.next() >> 40) * (2.0f / 16777216.0f) - 1.0f; };
                float coarse[COARSE + 1];
                for (float& c : coarse) { c = wobble(); }
                for (uint32_t k = 0; k <= spans; ++k) {
                    const float t = float(k) / float(spans);
                    Point q;
                    q.position = k == spans ? to : from + d * t;
                    if (k && k < spans) {
                        const float at = t * float(COARSE), w = 2.0f * t - 1.0f;
                        const uint32_t c = yr::min(uint32_t(at), COARSE - 1);
                        const float bend = coarse[c] + (coarse[c + 1] - coarse[c]) * (at - float(c));
                        q.position += side * ((bend * 0.65f + wobble() * 0.35f) * draw.jitter * (1.0f - w * w * w * w));
                    }
                    q.half = vec2(0, 0);
                    q.width = size[i] * (1.0f - draw.widthJitter * (float(widths.next() >> 40) * (1.0f / 16777216.0f)));
                    q.path = length * t;
                    for (uint32_t c = 0; c < 6; ++c) { q.value[c] = value[c][i]; }
                    points.pushBack(q);
                }
                append(straight, cell, false, uint8_t((p.ordinal()[i] * 0x9E3779B1u) >> 24), scroll);
                points.clear();
            }
        }
        const bool tails = e.child && !draw.beam;   // 부모마다의 띠가 목록에 섞여 있음
        order.clear();
        heads.clear();
        if (tails) {
            for (uint32_t i = 0; i < count; ++i) { order.pushBack((uint64_t(uint32_t(strip[i])) << 32) | i); }
            sort(order.begin(), order.end());
            if (draw.trail) { player.heads(emitter, &heads); }
            sort(heads.begin(), heads.end(), [](const EffectStripHead& a, const EffectStripHead& b) { return a.strip < b.strip; });
        }
        size_t head = 0;
        for (uint32_t k = 0; k < count && !draw.beam; ++k) {
            const uint32_t i = tails ? uint32_t(order[k]) : k;
            Point q;
            q.position = place(vec3(px[i], py[i], pz[i]), local, pose);
            q.half = place(vec3(ex[i], ey[i], ez[i]), local, vec3(0, 0, 0));
            q.width = size[i];
            q.path = path[i];
            for (uint32_t c = 0; c < 6; ++c) { q.value[c] = value[c][i]; }
            if (!std::isfinite(q.position.x + q.position.y + q.half.x + q.half.y + q.width)) {
                YR_DEBUG_ALERT("EffectStripBatch2D::update: 유한하지 않은 값", i);
                return false;
            }
            points.pushBack(q);
            const bool last = k + 1 == count;
            if (!last && strip[tails ? uint32_t(order[k + 1]) : k + 1] == strip[i]) { continue; }
            while (head < heads.size() && heads[head].strip < strip[i]) { ++head; }
            if (head < heads.size() && heads[head].strip == strip[i]) {   // 부모의 지금 자리
                q.position = place(heads[head].position, local, pose);
                q.path = heads[head].path;
                points.pushBack(q);
            }
            if (last && draw.trail && player.attached(emitter)) {   // 머리
                vec3 at = e.center;
                if (e.edged) { at += (e.edgeA + e.edgeB) * 0.5f; }
                const vec2 tail = q.position;
                q.position = place(at, true, pose);
                q.half = e.edged ? place((e.edgeB - e.edgeA) * 0.5f, true, vec3(0, 0, 0)) : vec2(0, 0);
                q.path += std::sqrt((q.position.x - tail.x) * (q.position.x - tail.x) + (q.position.y - tail.y) * (q.position.y - tail.y));
                points.pushBack(q);
            }
            append(draw, cell, e.edged, uint8_t((uint32_t(strip[i]) * 0x9E3779B1u) >> 24), scroll);
            points.clear();
        }

        // 3. 메시.
        const uint32_t segments = uint32_t(staging.size() / INSTANCE_STRIDE);
        Mesh m = instances;
        uint32_t cap = instanceCapacity;
        if (!m || segments > cap) {
            cap = yr::max(yr::max(p.capacity() * draw.smooth * spans, segments), cap * 2);
            MeshCreationOptions mo;
            mo.vertexCount = cap;
            mo.vertexStride = INSTANCE_STRIDE;
            mo.fixed = false;
            m = Graphics::createMesh(mo);
            if (!m) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("EffectStripBatch2D::update: 메시를 만들지 못함", cap, static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }
        if (segments && !m.update(staging.data(), segments)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("EffectStripBatch2D::update: 메시를 갱신하지 못함", segments, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = cap;
        instanceCount = segments;
        localBounds = segments ? building : AABB2D(vec2(pose.x, pose.y), vec2(pose.x, pose.y));
        return true;
    }

    void EffectStripBatch2D::apply(RenderItem2DBase* item) const {
        if (!item) { YR_DEBUG_ALERT("EffectStripBatch2D::apply: nullptr"); return; }
        SceneGeometry g;
        g.instances = instances;
        g.count = 4;
        if (!instanceCount) { g.kind = SceneGeometryKind::NONE; }   // EffectBatch2D::apply 와 같은 까닭
        g.instanceCount = instanceCount;
        item->setGeometry(g);
        if (!localBounds.isEmpty()) { item->setLocalAABB(localBounds); }
    }
}
