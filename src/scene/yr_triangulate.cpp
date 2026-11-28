// 단순 다각형 삼각화(yr_shape2d.h 의 detail::triangulatePolygon, spec-31 OS1b). 그래픽스와 따로 둔 것은 단위 시험(tests/unit/triangulate)이
// GPU 없이 링크하게 하려는 것입니다 — 그래서 yr_shape2d.h 를 넣지 않습니다(무거운 씬 헤더, 선언은 거기).
#include "../core/yr_array.h"
#include "../math/yr_math.h"

#include <cmath>
#include <cstdint>

namespace yr {
    namespace detail {
        bool triangulatePolygon(const vec2* points, uint32_t count, uint32_t base, Array<uint32_t>& out, Array<uint32_t>& work) {
            if (count < 3) { return true; }
            if (!points) { return false; }
            const size_t start = out.size();
            float area2 = 0.0f;
            for (uint32_t i = 0; i < count; ++i) {
                const vec2& a = points[i];
                const vec2& c = points[(i + 1) % count];
                area2 += a.x * c.y - c.x * a.y;
            }
            if (!std::isfinite(area2)) { return false; }
            if (area2 == 0.0f) { return true; }
            const float orient = area2 > 0.0f ? 1.0f : -1.0f;

            // 볼록(모든 꺾임이 같은 쪽이거나 일직선)이면 부채꼴.
            bool convex = true;
            for (uint32_t i = 0; i < count && convex; ++i) {
                const vec2& a = points[i];
                const vec2& p = points[(i + 1) % count];
                const vec2& c = points[(i + 2) % count];
                convex = ((p.x - a.x) * (c.y - p.y) - (p.y - a.y) * (c.x - p.x)) * orient >= 0.0f;
            }
            if (convex) {
                for (uint32_t i = 1; i + 1 < count; ++i) {
                    out.pushBack(base); out.pushBack(base + i); out.pushBack(base + i + 1);
                }
                return true;
            }

            // 귀 자르기: work = [앞 번호 count 개][뒤 번호 count 개] 의 고리.
            work.resize(size_t(count) * 2);
            uint32_t* prev = work.data();
            uint32_t* next = work.data() + count;
            for (uint32_t i = 0; i < count; ++i) { prev[i] = (i + count - 1) % count; next[i] = (i + 1) % count; }
            uint32_t left = count, i = 0, miss = 0;
            while (left > 3) {
                const uint32_t ia = prev[i], ic = next[i];
                const vec2& a = points[ia];
                const vec2& p = points[i];
                const vec2& c = points[ic];
                const float turn = ((p.x - a.x) * (c.y - p.y) - (p.y - a.y) * (c.x - p.x)) * orient;
                bool ear = turn > 0.0f;
                for (uint32_t k = next[ic]; ear && k != ia; k = next[k]) {
                    const vec2& q = points[k];
                    if ((q.x == a.x && q.y == a.y) || (q.x == p.x && q.y == p.y) || (q.x == c.x && q.y == c.y)) { continue; }
                    const float e0 = ((p.x - a.x) * (q.y - a.y) - (p.y - a.y) * (q.x - a.x)) * orient;
                    const float e1 = ((c.x - p.x) * (q.y - p.y) - (c.y - p.y) * (q.x - p.x)) * orient;
                    const float e2 = ((a.x - c.x) * (q.y - c.y) - (a.y - c.y) * (q.x - c.x)) * orient;
                    if (e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f) { ear = false; }   // 삼각형 안(변 위 포함)
                }
                // 막혔으면(한 바퀴 동안 귀 없음) 일직선 꼭짓점 하나를 삼각형 없이 뺍니다. 그것도 없으면 단순 다각형이 아님.
                const bool drop = !ear && miss >= left && turn == 0.0f;
                if (ear || drop) {
                    if (ear) { out.pushBack(base + ia); out.pushBack(base + i); out.pushBack(base + ic); }
                    next[ia] = ic;
                    prev[ic] = ia;
                    --left;
                    i = ic;
                    miss = 0;
                    continue;
                }
                if (miss >= 2 * left) { out.resize(start); return false; }
                ++miss;
                i = ic;
            }
            out.pushBack(base + prev[i]); out.pushBack(base + i); out.pushBack(base + next[i]);
            return true;
        }
    }
}
