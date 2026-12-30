// 머리 모양(yr_hair_groom.h, spec-33 H1).
#include "yr_hair_groom.h"
#include "../core/yr_log.h"
#include "../math/yr_random.h"

#include <cmath>
#include <cstring>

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

        /// 가르마는 앞쪽 두피에만 있습니다.
        constexpr float PART_FRONT = 0.1f;
        /// 두피 끝에서 이만큼 위까지 가닥이 차츰 촘촘해짐(hair_base_surface.glsl 의 SCALP_INSET 은 이 안).
        constexpr float HAIRLINE_SOFT = 0.09f;
        /// 빗은 다발이 빗은 거리의 어디까지 곧게 눕고, 그 거리를 지나 얼마를 더 가며 늘어지는가.
        constexpr float LAID = 0.6f, TURN = 0.5f;

        /// 뿌리 하나의 기준 가닥 고르기: 가장 가까운 GUIDES 개, 무게는 가장 먼 것에서 0 이 되는 제곱.
        class GuidePicker {
        public:
            /// guides 의 앞 shared 개에서만 고름(뒤의 것은 빗은 다발이 따로 가진 것).
            GuidePicker(const HairGroom& groom, const Array<HairGuide>& guides, uint32_t shared) : groom(groom), guides(guides), shared(shared) {}
            /// region 부위에 든 기준 가닥에서만 고름(그런 것이 없으면 모두에서). 부위끼리는 섞이지 않음.
            void pick(const vec3& d, uint32_t region, HairRoot* out) const {
                constexpr uint32_t K = HairRoot::GUIDES;
                uint32_t index[K] = {};
                float cosine[K];
                for (float& c : cosine) { c = -2.0f; }
                bool any = false;
                for (uint32_t i = 0; i < shared; ++i) { any = any || guides[i].region == region; }
                for (uint32_t i = 0; i < shared; ++i) {
                    if (any && guides[i].region != region) { continue; }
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
                    if (cosine[k] > -1.5f && groom.parted(d, guides[index[k]].direction, region)) { w[k] *= 1e-4f; }
                    if (cosine[k] < -1.5f || guides[index[k]].region != guides[index[0]].region) { w[k] = 0.0f; }
                    sum += w[k];
                }
                for (uint32_t k = 0; k < K; ++k) {
                    out->guide[k] = uint16_t(index[k]);
                    out->weight[k] = uint16_t(w[k] / sum * 65535.0f + 0.5f);
                }
                const uint32_t own = guides[index[0]].region;
                out->tieNode = own > 0 && own <= HairGroom::MAX_TIES ? HairGroom::TIE_NODE : 0;
            }
            /// 뿌리 r 이 섞는 것 가운데 늘려 기른 것이 있는가.
            bool lengthened(const HairRoot& r) const {
                bool any = false;
                for (uint32_t k = 0; k < HairRoot::GUIDES; ++k) { any = any || (r.weight[k] > 0 && guides[r.guide[k]].longer > 1.0f); }
                return any;
            }
            /// 뿌리 r 의 가닥이 원래 길이의 length 배이려면 섞은 곡선의 어디까지인가 0 ~ 1.
            float end(const HairRoot& r, float length) const {
                float natural = 0.0f, grown = 0.0f;
                for (uint32_t k = 0; k < HairRoot::GUIDES; ++k) {
                    const HairGuide& g = guides[r.guide[k]];
                    natural += float(r.weight[k]) * g.natural;
                    grown += float(r.weight[k]) * g.natural * g.longer;
                }
                const float ratio = natural * length >= grown ? 1.0f : natural * length / grown;
                const float tie = float(r.tieNode) / float(HairGuide::SEGMENTS);
                return tie + (1.0f - tie) * ratio;
            }

        private:
            const HairGroom& groom;
            const Array<HairGuide>& guides;
            const uint32_t shared;
        };
    }

    bool HairGroom::setHeadMesh(const vec3* points, uint32_t pointCount, const uint32_t* indices, uint32_t indexCount) {
        bool good = points && indices && indexCount > 0 && indexCount % 3 == 0;
        for (uint32_t i = 0; good && i < indexCount; ++i) { good = indices[i] < pointCount; }
        if (!good) { YR_DEBUG_ALERT("HairGroom::setHeadMesh: 메시", pointCount, indexCount); return false; }
        constexpr uint32_t N = HEAD_CELLS + 1;
        Array<float> nodes;
        nodes.resize(N * N);
        for (uint32_t i = 0; i < N * N; ++i) {
            // 팔면체로 편 자리 → 방향.
            const float u = float(i % N) * 2.0f / float(HEAD_CELLS) - 1.0f, v = float(i / N) * 2.0f / float(HEAD_CELLS) - 1.0f;
            vec3 d(u, 1.0f - std::fabs(u) - std::fabs(v), v);
            if (d.y < 0.0f) { d.x = (1.0f - std::fabs(v)) * (u < 0.0f ? -1.0f : 1.0f); d.z = (1.0f - std::fabs(u)) * (v < 0.0f ? -1.0f : 1.0f); }
            d = d.normal();
            const vec3 ray(d.x * headRadii.x, d.y * headRadii.y, d.z * headRadii.z);
            float nearest = MAX_RATIO;
            bool hit = false;
            for (uint32_t t = 0; t < indexCount; t += 3) {
                const vec3 a = points[indices[t]], e1 = points[indices[t + 1]] - a, e2 = points[indices[t + 2]] - a, h = ray.cross(e2);
                const float area = e1.dot(h);
                if (std::fabs(area) < 1e-12f) { continue; }
                const vec3 s = a * -1.0f, q = s.cross(e1);
                const float b = s.dot(h) / area, c = ray.dot(q) / area, at = e2.dot(q) / area;
                // 이웃한 삼각형 사이의 금으로 새지 않게 조금 넉넉히.
                if (b < -1e-5f || c < -1e-5f || b + c > 1.00001f || at < 0.1f || at >= nearest) { continue; }
                nearest = at;
                hit = true;
            }
            nodes[i] = hit ? nearest : 1.0f;
        }
        headNodes = static_cast<Array<float>&&>(nodes);
        return true;
    }

    float HairGroom::headRatio(const vec3& d) const {
        if (headNodes.empty()) { return 1.0f; }
        const float sum = std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z);
        if (!(sum > 1e-6f)) { return 1.0f; }
        float u = d.x / sum, v = d.z / sum;
        if (d.y < 0.0f) {
            const float x = u;
            u = (1.0f - std::fabs(v)) * (x < 0.0f ? -1.0f : 1.0f);
            v = (1.0f - std::fabs(x)) * (v < 0.0f ? -1.0f : 1.0f);
        }
        u = (u * 0.5f + 0.5f) * float(HEAD_CELLS);
        v = (v * 0.5f + 0.5f) * float(HEAD_CELLS);
        uint32_t x = uint32_t(u), y = uint32_t(v);
        if (x > HEAD_CELLS - 1) { x = HEAD_CELLS - 1; }
        if (y > HEAD_CELLS - 1) { y = HEAD_CELLS - 1; }
        u -= float(x);
        v -= float(y);
        return (headNode(x, y) * (1.0f - u) + headNode(x + 1, y) * u) * (1.0f - v) + (headNode(x, y + 1) * (1.0f - u) + headNode(x + 1, y + 1) * u) * v;
    }

    float HairGroom::headDepth(const vec3& p) const {
        const vec3 q(p.x / headRadii.x, p.y / headRadii.y, p.z / headRadii.z);
        return q.length() / headRatio(q);
    }

    float HairGroom::scalpHeight(const vec3& d) const {
        const float r = std::sqrt(d.x * d.x + d.z * d.z);
        const float t = ((r > 1e-6f ? d.z / r : 0.0f) * 0.5f + 0.5f) * float(HAIRLINE_KNOTS - 1);
        uint32_t i = uint32_t(t);
        if (i > HAIRLINE_KNOTS - 2) { i = HAIRLINE_KNOTS - 2; }
        const float f = t - float(i);
        // 점들을 지나는 곡선(Catmull-Rom) — 직선으로 이으면 묶은 머리에서 모서리가 드러남.
        const float a = hairline[i > 0 ? i - 1 : 0], b = hairline[i], c = hairline[i + 1], e = hairline[i + 2 < HAIRLINE_KNOTS ? i + 2 : HAIRLINE_KNOTS - 1];
        return d.y - (b + 0.5f * f * (c - a + f * (2.0f * a - 5.0f * b + 4.0f * c - e + f * (3.0f * (b - c) + e - a))));
    }

    uint32_t HairGroom::regionOf(const vec3& d) const {
        if (bangs.enabled && d.z > bangs.start && std::fabs(d.x) < bangs.width) { return BANGS; }
        for (uint32_t i = 0; i < uint32_t(ties.size()); ++i) {
            const vec4* r = ties[i].region;
            if (d.dot(vec3(r[0])) > r[0].w && d.dot(vec3(r[1])) > r[1].w) { return i + 1; }
        }
        return 0;
    }

    bool HairGroom::parted(const vec3& a, const vec3& b, uint32_t region) const {
        if (region == BANGS && bangs.sweep < 0.2f) { return false; }
        // 어느 한쪽이라도 앞이면 — 가르마 바로 뒤의 뿌리가 양옆을 함께 따르면 그 가닥이 얼굴 한가운데로 떨어짐.
        return (a.z > b.z ? a.z : b.z) >= PART_FRONT && (a.x < part) != (b.x < part);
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
        for (const HairCut& c : cuts) {
            if (!(c.length >= HairCut::SHORTEST && c.length <= HairCut::LONGEST)) { YR_DEBUG_ALERT("HairGroom::grow: 다발 길이", c.length); return false; }
        }
        for (const HairPlant& p : plants) {
            if (!(p.length >= HairCut::SHORTEST && p.length <= HairCut::LONGEST)) { YR_DEBUG_ALERT("HairGroom::grow: 심은 다발 길이", p.length); return false; }
            if (!(p.comb.length() <= HairPlant::FARTHEST)) { YR_DEBUG_ALERT("HairGroom::grow: 빗은 거리", p.comb.length()); return false; }
        }
        // 묶인 머리의 두께가 머릿속에 들지 않게 — 닿지 못할 자리로 당겨지면 겉면이 미는 것과 끝없이 다투어, 묶음이 다른 자리로 밀려나고 움직일 때마다 되돌아가려 함.
        for (HairTie& t : ties) {
            const float depth = headDepth(t.position), least = 1.01f + t.radius;
            if (depth >= least) { continue; }
            if (depth > 1e-3f) { t.position = t.position * (least / depth); }
            else { t.position = t.axis * (least / headDepth(t.axis)); }
        }
        Array<HairGuide> made;
        // 앞머리는 더 촘촘히 심으므로 두 번 돎: 나머지, 앞머리.
        const uint32_t bangsDensity = bangs.enabled ? uint32_t(float(o.guideDensity) * (bangs.guideDetail > 1.0f ? bangs.guideDetail : 1.0f)) : 0;
        if (bangs.enabled && !(bangs.length > 0.0f)) { YR_DEBUG_ALERT("HairGroom::grow: 앞머리 길이", bangs.length); return false; }
        const SpherePoints sphere(o.guideDensity, 0.0f), bangsSphere(bangsDensity ? bangsDensity : 1, 0.0f);
        const vec3 R = headRadii;
        // 그 뒤로 빗은 다발마다 하나.
        const uint32_t spread = o.guideDensity + bangsDensity;
        uint32_t shared = 0;
        Array<uint32_t> combed;
        for (uint32_t i = 0; i < spread + (planted ? uint32_t(plants.size()) : 0); ++i) {
            const HairPlant* const own = i < spread ? nullptr : &plants[i - spread];
            const vec3 d = own ? own->direction : i >= o.guideDensity ? bangsSphere.at(i - o.guideDensity) : sphere.at(i);
            const uint32_t region = regionOf(d);
            const bool forBangs = own ? region == BANGS : i >= o.guideDensity;
            if ((region == BANGS) != forBangs) { continue; }
            // 두피 끝 바로 바깥에도 심어, 끝의 가닥이 한쪽 기준만 따르지 않게.
            if (scalpHeight(d) <= (own ? 0.0f : -0.12f)) { continue; }
            if (own && (own->comb.length() < HairPlant::FAINTEST || (region > 0 && region <= MAX_TIES))) { continue; }
            HairGuide g;
            g.direction = d;
            // 이마 쪽은 frontLength, 옆·뒤는 length. 사이는 부드럽게.
            const float forward = d.z < 0.45f ? 0.0f : (d.z > 0.8f ? 1.0f : (d.z - 0.45f) / 0.35f);
            g.length = o.length + (o.frontLength - o.length) * (forward * forward * (3.0f - 2.0f * forward));
            if (forBangs) {
                // 이마의 두피 끝까지 내려오는 만큼을 더해 끝을 맞춤.
                const float edge = std::asin(hairline[HAIRLINE_KNOTS - 1]), rise = std::asin(d.y > 1.0f ? 1.0f : d.y) - edge;
                g.length = bangs.length + (rise > 0.0f ? rise : 0.0f);
            }
            g.region = region;
            if (own) {
                if (own->length > 1.0f) { g.longer = own->length; }
                combed.pushBack(i - spread);
            }
            else { ++shared; }
            made.pushBack(g);
        }
        if (shared < HairRoot::GUIDES) { YR_DEBUG_ALERT("HairGroom::grow: 두피에 든 기준 가닥이 모자람", shared); return false; }
        if (made.size() > MAX_GUIDES) { YR_DEBUG_ALERT("HairGroom::grow: 기준 가닥이 너무 많음", unsigned(made.size())); return false; }

        // 늘린 다발: 그 다발이 섞는 기준 가닥을 길게.
        const GuidePicker picker(*this, made, shared);
        for (uint32_t i = 0; i < uint32_t(planted ? plants.size() : cuts.size()); ++i) {
            const vec3 d = planted ? plants[i].direction : cuts[i].direction;
            const float times = planted ? plants[i].length : cuts[i].length;
            if (times <= 1.0f || (planted && scalpHeight(d) <= 0.0f)) { continue; }
            bool own = false;
            for (uint32_t c : combed) { own = own || (planted && c == i); }
            if (own) { continue; }
            HairRoot r;
            picker.pick(d, regionOf(d), &r);
            for (uint32_t k = 0; k < HairRoot::GUIDES; ++k) {
                HairGuide& g = made[r.guide[k]];
                if (r.weight[k] > 0 && g.longer < times) { g.longer = times; }
            }
        }

        for (uint32_t at = 0; at < uint32_t(made.size()); ++at) {
            HairGuide& g = made[at];
            const vec3 d = g.direction;
            const uint32_t region = g.region;
            const bool forBangs = region == BANGS;
            const vec3 n = vec3(d.x / R.x, d.y / R.y, d.z / R.z).normal();
            // 빗는 방향: 앞은 가르마 양옆, 뒤는 정수리에서 사방으로. 둘을 섞어 가르마가 뒤통수까지 가지 않게.
            const float side = d.x < part ? -1.0f : 1.0f;
            const float front = d.z < 0.0f ? 0.0f : d.z;
            // 앞머리를 떼었으면 나머지는 얼굴로 넘어오지 않게 모두 뒤로.
            const vec3 parted(side * (0.55f + 0.5f * front), -0.25f, d.z > 0.35f && !bangs.enabled ? 0.35f : -0.35f);
            // 사방으로는 위쪽에서만 — 넓은 자리 아래에서는 그 방향이 위로 거슬러 오르므로 곧장 아래로.
            const float top = d.y < 0.0f ? 0.0f : (d.y > 0.5f ? 1.0f : d.y * 2.0f);
            // 그 정수리는 가르마의 끝에 — 한가운데에 두면 옮긴 가르마와 정수리 사이에서 빗는 방향이 서로 거슬러 엉킴.
            const vec3 around = vec3((d.x - part) * top, top * 0.75f - 1.0f, d.z * top).normal();
            float b = (0.25f - d.z) / 0.4f;
            b = b < 0.0f ? 0.0f : (b > 1.0f ? 1.0f : b);
            vec3 comb = parted * (1.0f - b) + around * b;
            if (forBangs) {
                // 넘기는 방향은 가르마에서 멀수록 뚜렷.
                const float sweep = bangs.sweep < 0.2f ? 0.0f : side * bangs.sweep;
                comb = vec3(sweep * 1.6f + d.x * 0.3f, -0.6f, 1.0f - 0.8f * std::fabs(sweep));
            }
            // 손으로 빗은 다발: 그쪽으로, 빗은 거리까지는 늘어지지 않음.
            float held = 0.0f;
            if (at >= shared) {
                const vec3 c = plants[combed[at - shared]].comb;
                comb = vec3(c.x * R.x, c.y * R.y, c.z * R.z);
                held = comb.length();
            }
            // 두피 면에 눕힘. 옆·아래 뿌리에서 빗는 방향은 두피 바깥을 향하므로, 그대로 두면 거기서 난 가닥이 위에서 온 가닥을 뚫고 나옵니다.
            comb = comb - n * comb.dot(n) + vec3(0.0f, -1e-3f, 0.0f);
            vec3 v = (n * o.lift + comb.normal()).normal();
            vec3 p = vec3(d.x * R.x, d.y * R.y, d.z * R.z) * headRatio(d);
            g.natural = g.length;
            g.length = g.natural * g.longer;
            float h = g.length / float(HairGuide::SEGMENTS);
            if (held > 0.0f) {
                g.laid = held * LAID > g.length ? HairGuide::SEGMENTS : uint32_t(held * LAID / h);
                g.hung = held + TURN > g.length ? HairGuide::SEGMENTS : uint32_t((held + TURN) / h);
            }
            g.points[0] = p;
            g.shell[0] = 1.0f;
            uint32_t from = 1;
            float came = 0.0f;
            const bool tied = region > 0 && region <= MAX_TIES;
            if (tied) {
                // 뿌리에서 묶음까지: 두 끝을 잇는 끈을 머리(층) 밖에서 팽팽하게 당긴 길. 묶음 안의 자리는 뿌리가 묶음의 어느 쪽에서 오는가로.
                const HairTie& tie = ties[region - 1];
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
                        const float e = headDepth(q);
                        if (e < g.shell[k]) { q = q * (g.shell[k] / (e > 1e-3f ? e : 1e-3f)); }
                        g.points[k] = q;
                    }
                }
                // 묶음은 한데 모인 머리의 굵기만큼 두피에서 떠 있음(시뮬이 두피까지 가라앉히지 않게). 두피에 붙여 놓은 묶음은 놓은 자리 그대로.
                const float rise = headDepth(end), most = 1.01f + tie.radius;
                g.shell[TIE_NODE] = rise < 1.01f ? 1.01f : rise > most ? most : rise;
                came = 0.0f;
                for (uint32_t k = 1; k <= TIE_NODE; ++k) { came += (g.points[k] - g.points[k - 1]).length(); }
                g.natural = g.natural < came + 0.3f ? 0.3f : g.natural - came;
                g.length = came + g.natural * g.longer;
                h = (g.length - came) / float(HairGuide::SEGMENTS - TIE_NODE);
                from = TIE_NODE + 1;
                p = end;
                v = (axis + inside * tie.spread).normal();
            }
            // 마디 하나를 둘로 나누어 길러, 마디 수가 적어도 굽은 꼴은 매끄럽게.
            constexpr uint32_t FINE = 2;
            h /= float(FINE);
            for (uint32_t k = from; k <= HairGuide::SEGMENTS; ++k) {
                float shell = 1.0f;
                for (uint32_t f = 1; f <= FINE; ++f) {
                    // 빗은 거리의 앞뒤에서 차츰 무거워짐. 짧은 사이에 꺾이면 나란히 옮겨진 가닥들이 그 자리에서 엇갈림.
                    float weight = held > 0.0f ? (h * float((k - 1) * FINE + f) - held * LAID) / (held * (1.0f - LAID) + TURN) : 1.0f;
                    weight = weight < 0.0f ? 0.0f : weight > 1.0f ? 1.0f : weight;
                    v.y -= o.gravity * h * weight;
                    vec3 q = p + v.normal() * h;
                    // 뿌리에서 온 길이만큼 뜬 타원체 밖으로 — 멀리서 온 가닥이 위에 놓임.
                    // 묶음을 나온 꼬리는 당겨 묶은 머리 위로 넘어가므로 묶음에서부터 곧 그 층 위로.
                    shell = 1.01f + o.volume * (1.0f - std::exp(tied ? -6.0f * h * float((k - from) * FINE + f) : -1.6f * h * float((k - 1) * FINE + f)));
                    const float e = headDepth(q);
                    if (e < shell) { q = q * (shell / e); }
                    // 두피는 볼록해 곧게 가면 떠나므로, 누워 가는 동안은 그 층으로 눌러 둠.
                    else if (weight < 1.0f) { q = q * (weight + (1.0f - weight) * shell / e); }
                    v = (q - p).normal();
                    p = p + v * h;
                }
                g.points[k] = p;
                g.shell[k] = shell;
            }
        }
        guideList = static_cast<Array<HairGuide>&&>(made);
        sharedGuides = shared;
        strandList.clear();
        clumpList.clear();
        placeList.clear();
        return true;
    }

    bool HairGroom::scatter(const HairScatterOptions& o) {
        if (guideList.empty()) { YR_DEBUG_ALERT("HairGroom::scatter: 기준 가닥이 없음(grow 먼저)"); return false; }
        const vec3 R = headRadii;
        const GuidePicker picker(*this, guideList, sharedGuides);
        Rng rng(o.seed);

        // 다발: 조금 흩어 놓아 줄이 보이지 않게.
        Array<HairRoot> clumps;
        Array<HairClump> places;
        const uint32_t bangsDensity = bangs.enabled ? uint32_t(float(o.clumpDensity) * (bangs.clumpDetail > 0.0f ? bangs.clumpDetail : 0.0f)) : 0;
        const SpherePoints clumpSphere(o.clumpDensity ? o.clumpDensity : 1, 2.0f), bangsSphere(bangsDensity ? bangsDensity : 1, 2.0f);
        for (uint32_t i = 0; i < o.clumpDensity + bangsDensity; ++i) {
            const bool forBangs = i >= o.clumpDensity;
            const float clumpJitter = 0.9f / std::sqrt(float(forBangs ? bangsDensity : o.clumpDensity));
            vec3 d = forBangs ? bangsSphere.at(i - o.clumpDensity) : clumpSphere.at(i);
            for (uint32_t c = 0; c < 3; ++c) { d[c] += (float(rng.nextDouble01()) - 0.5f) * 2.0f * clumpJitter; }
            d = d.normal();
            const float random = float(rng.nextDouble01());
            const uint32_t region = regionOf(d);
            if (scalpHeight(d) <= 0.0f || (region == BANGS) != forBangs) { continue; }
            HairRoot r;
            const float ratio = headRatio(d);
            r.x = d.x * R.x * ratio; r.y = d.y * R.y * ratio; r.z = d.z * R.z * ratio;
            r.random = random;
            picker.pick(d, region, &r);
            clumps.pushBack(r);
            HairClump place;
            place.direction = d;
            place.region = region;
            places.pushBack(place);
        }
        if (clumps.empty()) { YR_DEBUG_ALERT("HairGroom::scatter: 두피에 든 다발이 없음", o.clumpDensity); return false; }

        // 길이를 따로 정한 다발. 다발이 성겨져 둘이 한 다발에 걸리면 가까운 것.
        Array<float> nearest;
        nearest.assign(places.size(), -2.0f);
        for (const HairCut& c : cuts) {
            const uint32_t region = regionOf(c.direction), density = region == BANGS ? bangsDensity : o.clumpDensity;
            uint32_t own = 0;
            float best = -2.0f;
            for (uint32_t i = 0; i < uint32_t(places.size()); ++i) {
                const float g = places[i].region == region ? c.direction.dot(places[i].direction) : -2.0f;
                if (g > best) { best = g; own = i; }
            }
            if (best < std::cos(std::sqrt(12.566371f / float(density ? density : 1))) || best <= nearest[own]) { continue; }
            nearest[own] = best;
            places[own].length = c.length;
        }
        for (uint32_t i = 0; i < uint32_t(places.size()); ++i) { places[i].end = picker.end(clumps[i], places[i].length) * float(HairGuide::SEGMENTS); }

        // 가닥: 가장 가까운 다발에 듦.
        Array<HairRoot> loose;
        const SpherePoints strandSphere(o.strandDensity ? o.strandDensity : 1, 1.0f);
        const float strandJitter = 0.6f / std::sqrt(float(o.strandDensity ? o.strandDensity : 1));
        for (uint32_t i = 0; i < o.strandDensity; ++i) {
            vec3 d = strandSphere.at(i);
            for (uint32_t c = 0; c < 3; ++c) { d[c] += (float(rng.nextDouble01()) - 0.5f) * 2.0f * strandJitter; }
            d = d.normal();
            const float random = float(rng.nextDouble01());
            // 두피 끝에서는 드물게 나기 시작함(난수는 있던 것에서 — 나머지 가닥의 자리가 바뀌지 않게).
            const float inside = scalpHeight(d) / HAIRLINE_SOFT;
            if (inside <= std::fmod(random * 977.0f, 1.0f)) { continue; }
            const uint32_t region = regionOf(d);
            uint32_t own = 0;
            float best = -16.0f;
            for (uint32_t c = 0; c < uint32_t(clumps.size()); ++c) {
                float g = d.dot(places[c].direction);
                if (g + 0.0f <= best) { continue; }
                if (parted(d, places[c].direction, region)) { g -= 2.0f; }
                if (places[c].region != region) { g -= 8.0f; }
                if (g > best) { best = g; own = c; }
            }
            HairRoot r;
            const float ratio = headRatio(d);
            r.x = d.x * R.x * ratio; r.y = d.y * R.y * ratio; r.z = d.z * R.z * ratio;
            r.random = random;
            r.first = own;
            picker.pick(d, region, &r);
            // 늘려 기른 기준 가닥과 아닌 것은 같은 마디라도 온 길이가 달라, 다발과 다르게 섞으면 가닥이 다발을 벗어남.
            if (picker.lengthened(r) || picker.lengthened(clumps[own])) {
                for (uint32_t k = 0; k < HairRoot::GUIDES; ++k) { r.guide[k] = clumps[own].guide[k]; r.weight[k] = clumps[own].weight[k]; }
                r.tieNode = clumps[own].tieNode;
            }
            r.count = (inside < 1.5f ? uint32_t(255.0f * (1.0f - inside / 1.5f)) : 0) | uint32_t(places[own].end / float(HairGuide::SEGMENTS) * 65535.0f + 0.5f) << 8;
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
        placeList = static_cast<Array<HairClump>&&>(places);
        return true;
    }

    bool HairGroom::plant(uint64_t seed) {
        if (guideList.empty()) { YR_DEBUG_ALERT("HairGroom::plant: 기준 가닥이 없음(grow 먼저)"); return false; }
        for (const HairPlant& p : plants) {
            if (!(p.radius >= HairPlant::SMALLEST && p.radius <= HairPlant::LARGEST) || p.strands == 0 || p.strands > HairPlant::MAX_STRANDS || !(std::fabs(p.direction.length() - 1.0f) < 0.01f)) {
                YR_DEBUG_ALERT("HairGroom::plant: 심은 다발의 값", p.radius, p.strands, p.direction.length());
                return false;
            }
        }
        const vec3 R = headRadii;
        const GuidePicker picker(*this, guideList, sharedGuides);
        Array<HairRoot> clumps, strands;
        Array<HairClump> places;
        uint32_t next = sharedGuides;   // 빗은 다발의 기준 가닥 차례
        for (const HairPlant& p : plants) {
            const vec3 center = p.direction;
            if (scalpHeight(center) <= 0.0f) { continue; }
            // 난수는 심은 자리에서만 나옴 — 차례가 바뀌어도 같은 다발.
            uint32_t bits[3];
            std::memcpy(bits, &center.x, sizeof(bits));
            Rng rng(seed ^ (uint64_t(bits[0]) << 32 | bits[1]) ^ uint64_t(bits[2]) * 0x9E3779B97F4A7C15ull);
            HairRoot c;
            float ratio = headRatio(center);
            c.x = center.x * R.x * ratio; c.y = center.y * R.y * ratio; c.z = center.z * R.z * ratio;
            c.random = float(rng.nextDouble01());
            c.first = uint32_t(strands.size());
            const uint32_t region = regionOf(center);
            const bool combed = p.comb.length() >= HairPlant::FAINTEST && !(region > 0 && region <= MAX_TIES);
            if (combed) {
                if (next >= guideList.size() || (guideList[next].direction - center).length() > 1e-6f) {
                    YR_DEBUG_ALERT("HairGroom::plant: 빗은 다발의 기준 가닥이 없음(grow 먼저)", next);
                    return false;
                }
                for (uint32_t k = 0; k < HairRoot::GUIDES; ++k) { c.guide[k] = uint16_t(next); }
                c.weight[0] = 65535;
                ++next;
            }
            else { picker.pick(center, region, &c); }
            HairClump place;
            place.direction = center;
            place.region = region;
            place.length = p.length;
            place.form = p.form;
            place.end = picker.end(c, p.length) * float(HairGuide::SEGMENTS);
            const vec3 u = center.cross(std::fabs(center.y) < 0.9f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f)).normal(), v = center.cross(u);
            const float jitter = 0.6f / std::sqrt(float(p.strands));
            uint32_t count = 0;
            for (uint32_t i = 0; i < p.strands; ++i) {
                // 해바라기 배열의 원판을 겉면에 얹음.
                const float a = float(std::fmod(2.399963229728653 * (double(i) + 0.5), 6.283185307179586)), far = std::sqrt((float(i) + 0.5f) / float(p.strands));
                float x = far * std::cos(a) + (float(rng.nextDouble01()) - 0.5f) * jitter, y = far * std::sin(a) + (float(rng.nextDouble01()) - 0.5f) * jitter;
                const float random = float(rng.nextDouble01()), out = std::sqrt(x * x + y * y), angle = out * p.radius;
                const float across = out > 1e-6f ? std::sin(angle) / out : 0.0f;
                const vec3 d = (center * std::cos(angle) + u * (x * across) + v * (y * across)).normal();
                const float inside = scalpHeight(d) / HAIRLINE_SOFT;
                if (inside <= std::fmod(random * 977.0f, 1.0f)) { continue; }
                HairRoot r;
                ratio = headRatio(d);
                r.x = d.x * R.x * ratio; r.y = d.y * R.y * ratio; r.z = d.z * R.z * ratio;
                r.random = random;
                r.first = uint32_t(clumps.size());
                picker.pick(d, region, &r);
                // 구역이 부위나 가르마에 걸쳐도 다발은 한 덩어리로 — 한가운데가 가는 쪽을 따름. 늘려 기른 기준 가닥은 scatter 와 같은 까닭.
                if (combed || regionOf(d) != region || parted(d, center, region) || picker.lengthened(r) || picker.lengthened(c)) {
                    for (uint32_t k = 0; k < HairRoot::GUIDES; ++k) { r.guide[k] = c.guide[k]; r.weight[k] = c.weight[k]; }
                    r.tieNode = c.tieNode;
                }
                r.count = (inside < 1.5f ? uint32_t(255.0f * (1.0f - inside / 1.5f)) : 0) | uint32_t(place.end / float(HairGuide::SEGMENTS) * 65535.0f + 0.5f) << 8;
                strands.pushBack(r);
                ++count;
            }
            if (count == 0) { continue; }
            c.count = count;
            if (p.form == HairPlant::Form::ROUND) { c.count = count | (uint32_t(p.radius / HairPlant::LARGEST * 254.0f) + 1) << 16; }
            clumps.pushBack(c);
            places.pushBack(place);
        }
        clumpList = static_cast<Array<HairRoot>&&>(clumps);
        strandList = static_cast<Array<HairRoot>&&>(strands);
        placeList = static_cast<Array<HairClump>&&>(places);
        return true;
    }
}
