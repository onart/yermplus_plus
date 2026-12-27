// 머리 모양(yr_hair_groom.h, spec-33 H1).
#include "yr_hair_groom.h"
#include "../core/yr_log.h"
#include "../math/yr_random.h"

#include <cmath>

namespace yr {
    namespace {
        /// 구 위에 고르게 놓인 n 방향(피보나치 나선). turn 은 처음 방위(라디안) — 여러 벌의 자리가 겹치지 않게.
        class SpherePoints {
        public:
            SpherePoints(uint32_t n, float turn) : n(n), turn(turn) {}
            vec3 at(uint32_t i) const {
                const float y = 1.0f - 2.0f * (float(i) + 0.5f) / float(n);
                // 황금각을 double 로 — 큰 번호에서도 방위가 뭉개지지 않게.
                const float a = float(std::fmod(2.399963229728653 * (double(i) + 0.5), 6.283185307179586)) + turn;
                const float r = std::sqrt(1.0f - y * y);
                return vec3(r * std::cos(a), y, r * std::sin(a));
            }

        private:
            uint32_t n;
            float turn;
        };

        /// 가르마는 앞쪽 두피에만 있습니다. 이보다 앞에서 난 가닥은 가르마 건너편의 기준 가닥·다발을 따르지 않습니다.
        constexpr float PART_FRONT = 0.1f;

        /// 뿌리 하나의 기준 가닥 고르기: 가장 가까운 GUIDES 개, 무게는 가장 먼 것에서 0 이 되는 제곱.
        class GuidePicker {
        public:
            explicit GuidePicker(const Array<HairGuide>& guides) : guides(guides) {}
            /// tie 의 묶음에 든 기준 가닥에서만 고름(그런 것이 없으면 모두에서). 묶인 머리와 안 묶인 머리는 섞이지 않음.
            void pick(const vec3& d, uint32_t tie, HairRoot* out) const {
                constexpr uint32_t K = HairRoot::GUIDES;
                uint32_t index[K] = {};
                float cosine[K];
                for (float& c : cosine) { c = -2.0f; }
                bool any = false;
                for (const HairGuide& g : guides) { any = any || g.tie == tie; }
                for (uint32_t i = 0; i < uint32_t(guides.size()); ++i) {
                    if (any && guides[i].tie != tie) { continue; }
                    const float c = d.dot(guides[i].direction);
                    if (c <= cosine[K - 1]) { continue; }
                    uint32_t k = K - 1;
                    for (; k > 0 && cosine[k - 1] < c; --k) { cosine[k] = cosine[k - 1]; index[k] = index[k - 1]; }
                    cosine[k] = c;
                    index[k] = i;
                }
                float w[K], sum = 0.0f;
                const float farthest = std::acos(cosine[K - 1] < -1.0f ? -1.0f : cosine[K - 1]) + 1e-5f;
                for (uint32_t k = 0; k < K; ++k) {
                    const float a = std::acos(cosine[k] > 1.0f ? 1.0f : (cosine[k] < -1.0f ? -1.0f : cosine[k]));
                    const float n = 1.0f - a / farthest;
                    w[k] = n * n + 1e-6f;
                    if (d.z >= PART_FRONT && (guides[index[k]].direction.x < 0.0f) != (d.x < 0.0f)) { w[k] *= 1e-4f; }
                    if (cosine[k] < -1.5f || guides[index[k]].tie != guides[index[0]].tie) { w[k] = 0.0f; }
                    sum += w[k];
                }
                for (uint32_t k = 0; k < K; ++k) {
                    out->guide[k] = uint16_t(index[k]);
                    out->weight[k] = uint16_t(w[k] / sum * 65535.0f + 0.5f);
                }
                out->tieNode = guides[index[0]].tie ? HairGroom::TIE_NODE : 0;
            }

        private:
            const Array<HairGuide>& guides;
        };
    }

    float HairGroom::scalpHeight(const vec3& d) const {
        const float r = std::sqrt(d.x * d.x + d.z * d.z);
        const float t = ((r > 1e-6f ? d.z / r : 0.0f) * 0.5f + 0.5f) * float(HAIRLINE_KNOTS - 1);
        uint32_t i = uint32_t(t);
        if (i > HAIRLINE_KNOTS - 2) { i = HAIRLINE_KNOTS - 2; }
        const float f = t - float(i);
        return d.y - (hairline[i] * (1.0f - f) + hairline[i + 1] * f);
    }

    uint32_t HairGroom::tieOf(const vec3& d) const {
        for (uint32_t i = 0; i < uint32_t(ties.size()); ++i) {
            const vec4* r = ties[i].region;
            if (d.dot(vec3(r[0])) > r[0].w && d.dot(vec3(r[1])) > r[1].w) { return i + 1; }
        }
        return 0;
    }

    bool HairGroom::grow(const HairGrowOptions& o) {
        if (o.guideDensity < HairRoot::GUIDES || o.guideDensity > MAX_GUIDES || !(o.length > 0.0f) || !(o.frontLength > 0.0f)) {
            YR_DEBUG_ALERT("HairGroom::grow: 옵션", o.guideDensity, o.length, o.frontLength);
            return false;
        }
        if (ties.size() > MAX_TIES) { YR_DEBUG_ALERT("HairGroom::grow: 묶음이 너무 많음", unsigned(ties.size())); return false; }
        for (const HairTie& t : ties) {
            if (!(t.radius > 0.0f) || !(t.axis.length() > 1e-6f)) { YR_DEBUG_ALERT("HairGroom::grow: 묶음의 굵기·축", t.radius); return false; }
        }
        Array<HairGuide> made;
        const SpherePoints sphere(o.guideDensity, 0.0f);
        const vec3 R = headRadii;
        for (uint32_t i = 0; i < o.guideDensity; ++i) {
            const vec3 d = sphere.at(i);
            // 두피 끝 바로 바깥에도 심어, 끝의 가닥이 한쪽 기준만 따르지 않게.
            if (scalpHeight(d) <= -0.12f) { continue; }
            HairGuide g;
            g.direction = d;
            // 이마 쪽은 frontLength, 옆·뒤는 length. 사이는 부드럽게.
            const float forward = d.z < 0.45f ? 0.0f : (d.z > 0.8f ? 1.0f : (d.z - 0.45f) / 0.35f);
            g.length = o.length + (o.frontLength - o.length) * (forward * forward * (3.0f - 2.0f * forward));
            const vec3 n = vec3(d.x / R.x, d.y / R.y, d.z / R.z).normal();
            // 빗는 방향: 앞은 가르마 양옆, 뒤는 정수리에서 사방으로. 둘을 섞어 가르마가 뒤통수까지 가지 않게.
            const float side = d.x < 0.0f ? -1.0f : 1.0f;
            const float front = d.z < 0.0f ? 0.0f : d.z;
            const vec3 parted(side * (0.55f + 0.5f * front), -0.25f, d.z > 0.35f ? 0.35f : -0.35f);
            // 사방으로는 위쪽에서만 — 넓은 자리 아래에서는 그 방향이 위로 거슬러 오르므로 곧장 아래로.
            const float top = d.y < 0.0f ? 0.0f : (d.y > 0.5f ? 1.0f : d.y * 2.0f);
            const vec3 around = vec3(d.x * top, top * 0.75f - 1.0f, d.z * top).normal();
            float b = (0.25f - d.z) / 0.4f;
            b = b < 0.0f ? 0.0f : (b > 1.0f ? 1.0f : b);
            // 두피 면에 눕힘. 옆·아래 뿌리에서 빗는 방향은 두피 바깥을 향하므로, 그대로 두면 거기서 난 가닥이 위에서 온 가닥을 뚫고 나옵니다.
            vec3 comb = parted * (1.0f - b) + around * b;
            comb = comb - n * comb.dot(n) + vec3(0.0f, -1e-3f, 0.0f);
            vec3 v = (n * o.lift + comb.normal()).normal();
            vec3 p(d.x * R.x, d.y * R.y, d.z * R.z);
            float h = g.length / float(HairGuide::SEGMENTS);
            g.points[0] = p;
            g.shell[0] = 1.0f;
            uint32_t from = 1;
            float came = 0.0f;
            g.tie = tieOf(d);
            if (g.tie) {
                // 뿌리에서 묶음까지: 두 끝을 잇는 끈을 머리(층) 밖에서 팽팽하게 당긴 길. 묶음 안의 자리는 뿌리가 묶음의 어느 쪽에서 오는가로.
                const HairTie& tie = ties[g.tie - 1];
                const vec3 axis = tie.axis.normal();
                vec3 ring = p - tie.position;
                ring = ring - axis * ring.dot(axis);
                const vec3 inside = ring / (ring.length() + 0.2f);
                const vec3 end = tie.position + inside * tie.radius;
                for (uint32_t k = 1; k <= TIE_NODE; ++k) { g.points[k] = p + (end - p) * (float(k) / float(TIE_NODE)); }
                for (uint32_t n = 0; n < 300; ++n) {
                    came = 0.0f;
                    for (uint32_t k = 1; k < TIE_NODE; ++k) {
                        vec3 q = (g.points[k - 1] + g.points[k + 1]) * 0.5f;
                        came += (g.points[k] - g.points[k - 1]).length();
                        // 묶음 가까이에서는 층이 서로 만남.
                        g.shell[k] = 1.01f + o.volume * (1.0f - std::exp(-1.6f * came)) * (1.0f - float(k) / float(TIE_NODE));
                        const float e = vec3(q.x / R.x, q.y / R.y, q.z / R.z).length();
                        if (e < g.shell[k]) { q = q * (g.shell[k] / (e > 1e-3f ? e : 1e-3f)); }
                        g.points[k] = q;
                    }
                }
                g.shell[TIE_NODE] = 1.01f;
                came = 0.0f;
                for (uint32_t k = 1; k <= TIE_NODE; ++k) { came += (g.points[k] - g.points[k - 1]).length(); }
                if (g.length < came + 0.3f) { g.length = came + 0.3f; }
                h = (g.length - came) / float(HairGuide::SEGMENTS - TIE_NODE);
                from = TIE_NODE + 1;
                p = end;
                v = (axis + inside * tie.spread).normal();
            }
            for (uint32_t k = from; k <= HairGuide::SEGMENTS; ++k) {
                v.y -= o.gravity * h;
                vec3 q = p + v.normal() * h;
                // 뿌리에서 온 길이만큼 뜬 타원체 밖으로 — 멀리서 온 가닥이 위에 놓임.
                const float shell = 1.01f + o.volume * (g.tie ? 0.0f : 1.0f - std::exp(-1.6f * h * float(k)));
                const float e = vec3(q.x / R.x, q.y / R.y, q.z / R.z).length();
                if (e < shell) { q = q * (shell / e); }
                v = (q - p).normal();
                p = p + v * h;
                g.points[k] = p;
                g.shell[k] = shell;
            }
            made.pushBack(g);
        }
        if (made.size() < HairRoot::GUIDES) { YR_DEBUG_ALERT("HairGroom::grow: 두피에 든 기준 가닥이 모자람", unsigned(made.size())); return false; }
        guideList = static_cast<Array<HairGuide>&&>(made);
        strandList.clear();
        clumpList.clear();
        return true;
    }

    bool HairGroom::scatter(const HairScatterOptions& o) {
        if (guideList.empty()) { YR_DEBUG_ALERT("HairGroom::scatter: 기준 가닥이 없음(grow 먼저)"); return false; }
        const vec3 R = headRadii;
        const GuidePicker picker(guideList);
        Rng rng(o.seed);

        // 다발: 조금 흩어 놓아 줄이 보이지 않게.
        Array<HairRoot> clumps;
        Array<vec3> clumpDirections;
        Array<uint32_t> clumpTies;
        const SpherePoints clumpSphere(o.clumpDensity ? o.clumpDensity : 1, 2.0f);
        const float clumpJitter = 0.9f / std::sqrt(float(o.clumpDensity ? o.clumpDensity : 1));
        for (uint32_t i = 0; i < o.clumpDensity; ++i) {
            vec3 d = clumpSphere.at(i);
            for (uint32_t c = 0; c < 3; ++c) { d[c] += (float(rng.nextDouble01()) - 0.5f) * 2.0f * clumpJitter; }
            d = d.normal();
            const float random = float(rng.nextDouble01());
            if (scalpHeight(d) <= 0.0f) { continue; }
            HairRoot r;
            r.x = d.x * R.x; r.y = d.y * R.y; r.z = d.z * R.z;
            r.random = random;
            picker.pick(d, tieOf(d), &r);
            clumps.pushBack(r);
            clumpDirections.pushBack(d);
            clumpTies.pushBack(tieOf(d));
        }
        if (clumps.empty()) { YR_DEBUG_ALERT("HairGroom::scatter: 두피에 든 다발이 없음", o.clumpDensity); return false; }

        // 가닥: 가장 가까운 다발에 듦.
        Array<HairRoot> loose;
        const SpherePoints strandSphere(o.strandDensity ? o.strandDensity : 1, 1.0f);
        const float strandJitter = 0.6f / std::sqrt(float(o.strandDensity ? o.strandDensity : 1));
        for (uint32_t i = 0; i < o.strandDensity; ++i) {
            vec3 d = strandSphere.at(i);
            for (uint32_t c = 0; c < 3; ++c) { d[c] += (float(rng.nextDouble01()) - 0.5f) * 2.0f * strandJitter; }
            d = d.normal();
            const float random = float(rng.nextDouble01());
            if (scalpHeight(d) <= 0.0f) { continue; }
            const uint32_t tie = tieOf(d);
            uint32_t own = 0;
            float best = -16.0f;
            for (uint32_t c = 0; c < uint32_t(clumps.size()); ++c) {
                float g = d.dot(clumpDirections[c]);
                if (g + 0.0f <= best) { continue; }
                if (d.z > PART_FRONT && (clumpDirections[c].x < 0.0f) != (d.x < 0.0f)) { g -= 1.0f; }
                if (clumpTies[c] != tie) { g -= 8.0f; }
                if (g > best) { best = g; own = c; }
            }
            HairRoot r;
            r.x = d.x * R.x; r.y = d.y * R.y; r.z = d.z * R.z;
            r.random = random;
            r.first = own;
            picker.pick(d, tie, &r);
            ++clumps[own].count;
            loose.pushBack(r);
        }
        if (loose.empty()) { YR_DEBUG_ALERT("HairGroom::scatter: 두피에 든 가닥이 없음", o.strandDensity); return false; }

        // 다발 차례로 늘어놓기(개수 정렬).
        uint32_t at = 0;
        for (HairRoot& c : clumps) { c.first = at; at += c.count; c.count = 0; }
        Array<HairRoot> ordered;
        ordered.resize(loose.size());
        for (const HairRoot& r : loose) {
            HairRoot& c = clumps[r.first];
            ordered[c.first + c.count++] = r;
        }
        clumpList = static_cast<Array<HairRoot>&&>(clumps);
        strandList = static_cast<Array<HairRoot>&&>(ordered);
        return true;
    }
}
