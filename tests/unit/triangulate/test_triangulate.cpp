// 다각형 삼각화(spec-31 OS1b, src/scene/yr_triangulate.cpp 의 detail::triangulatePolygon) 단위 시험.
// 모양마다 본 것: 성공, 삼각형 수(n − 2, 일직선 꼭짓점을 뺀 수까지), 번호 범위·base 더함·앞 내용 보존, 넓이 합 = 다각형 넓이,
// 모든 삼각형이 다각형과 같은 감김(넓이 ≥ 0), 두 감김 방향, 볼록(부채꼴)·오목(귀 자르기)·일직선 점·되풀이 호출(작업 칸 다시 씀).
// 실패 쪽: 유한하지 않은 점은 false 이고 붙이던 것을 되돌림, 점 셋 미만·넓이 0 은 아무것도 붙이지 않고 true.
#include "../../../src/core/yr_array.h"
#include "../../../src/math/yr_math.h"

#include <cmath>
#include <cstdint>
#include <cstdio>

namespace yr {
    namespace detail {
        bool triangulatePolygon(const vec2* points, uint32_t count, uint32_t base, Array<uint32_t>& out, Array<uint32_t>& work);
    }
}

using yr::vec2;

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    double area2(const vec2& a, const vec2& b, const vec2& c) {
        return (double(b.x) - a.x) * (double(c.y) - a.y) - (double(b.y) - a.y) * (double(c.x) - a.x);
    }

    double polyArea2(const vec2* p, uint32_t n) {
        double s = 0;
        for (uint32_t i = 0; i < n; ++i) { s += double(p[i].x) * p[(i + 1) % n].y - double(p[(i + 1) % n].x) * p[i].y; }
        return s;
    }

    /// 모양 하나를 삼각화해 검사합니다. dropped = 삼각형 없이 빠질 일직선 꼭짓점 수.
    void check(const char* name, const vec2* p, uint32_t n, uint32_t dropped) {
        yr::Array<uint32_t> out, work;
        out.pushBack(777u);   // 앞 내용 보존
        const uint32_t base = 100;
        const bool ok = yr::detail::triangulatePolygon(p, n, base, out, work);
        char what[128];
        std::snprintf(what, sizeof(what), "%s: ok", name);
        expect(ok, what);
        if (!ok) { return; }
        const size_t tris = (out.size() - 1) / 3;
        std::snprintf(what, sizeof(what), "%s: 삼각형 수 %zu (기대 %u)", name, tris, n - 2 - dropped);
        expect((out.size() - 1) % 3 == 0 && tris == n - 2 - dropped, what);
        std::snprintf(what, sizeof(what), "%s: 앞 내용", name);
        expect(out[0] == 777u, what);
        const double whole = polyArea2(p, n);
        double sum = 0;
        bool range = true, wind = true;
        for (size_t t = 0; t < tris; ++t) {
            const uint32_t i0 = out[1 + 3 * t], i1 = out[2 + 3 * t], i2 = out[3 + 3 * t];
            if (i0 < base || i1 < base || i2 < base || i0 >= base + n || i1 >= base + n || i2 >= base + n) { range = false; continue; }
            const double a = area2(p[i0 - base], p[i1 - base], p[i2 - base]);
            if (a * whole < -1e-6 * std::fabs(whole)) { wind = false; }
            sum += a;
        }
        std::snprintf(what, sizeof(what), "%s: 번호 범위", name);
        expect(range, what);
        std::snprintf(what, sizeof(what), "%s: 감김", name);
        expect(wind, what);
        std::snprintf(what, sizeof(what), "%s: 넓이 %g vs %g", name, sum, whole);
        expect(std::fabs(sum - whole) <= 1e-4 * std::fabs(whole), what);

        // 거꾸로 감은 것도.
        yr::Array<vec2> rev;
        for (uint32_t i = 0; i < n; ++i) { rev.pushBack(p[n - 1 - i]); }
        out.clear();
        const bool okr = yr::detail::triangulatePolygon(rev.data(), n, 0, out, work);
        double sumr = 0;
        for (size_t t = 0; okr && t < out.size() / 3; ++t) { sumr += area2(rev[out[3 * t]], rev[out[3 * t + 1]], rev[out[3 * t + 2]]); }
        std::snprintf(what, sizeof(what), "%s: 거꾸로 감음 넓이 %g vs %g", name, sumr, -whole);
        expect(okr && out.size() / 3 == n - 2 - dropped && std::fabs(sumr + whole) <= 1e-4 * std::fabs(whole), what);
        std::printf("%-12s n %3u -> %zu tris ok\n", name, n, tris);
    }
}

int main() {
    const vec2 tri[3] = { vec2(0, 0), vec2(4, 0), vec2(0, 3) };
    check("triangle", tri, 3, 0);
    const vec2 square[4] = { vec2(0, 0), vec2(10, 0), vec2(10, 10), vec2(0, 10) };
    check("square", square, 4, 0);
    const vec2 lshape[6] = { vec2(0, 0), vec2(6, 0), vec2(6, 2), vec2(2, 2), vec2(2, 6), vec2(0, 6) };
    check("L", lshape, 6, 0);
    // 변 위 일직선 점이 있는 오목 모양(일직선 꼭짓점은 귀가 아니라 삼각형 없이 빠질 수 있음 — 넓이·감김이 맞으면 수는 n−2 이하).
    const vec2 notch[7] = { vec2(0, 0), vec2(5, 0), vec2(10, 0), vec2(10, 10), vec2(5, 4), vec2(0, 10), vec2(0, 5) };
    {
        yr::Array<uint32_t> out, work;
        const bool ok = yr::detail::triangulatePolygon(notch, 7, 0, out, work);
        double sum = 0;
        for (size_t t = 0; ok && t < out.size() / 3; ++t) { sum += area2(notch[out[3 * t]], notch[out[3 * t + 1]], notch[out[3 * t + 2]]); }
        expect(ok && std::fabs(sum - polyArea2(notch, 7)) < 1e-3, "notch: 일직선 점 넓이");
        std::printf("%-12s n %3u -> %zu tris ok\n", "notch", 7u, out.size() / 3);
    }
    // 별(오목 꼭짓점 절반).
    vec2 star[10];
    for (uint32_t i = 0; i < 10; ++i) {
        const float a = 6.2831853f * float(i) / 10.0f, r = (i & 1) ? 4.0f : 10.0f;
        star[i] = vec2(r * std::cos(a), r * std::sin(a));
    }
    check("star", star, 10, 0);
    // 빗살(오목 꼭짓점이 많은 모양).
    yr::Array<vec2> comb;
    for (uint32_t i = 0; i < 12; ++i) { comb.pushBack(vec2(float(i) * 2.0f, (i & 1) ? 2.0f : 10.0f)); }
    comb.pushBack(vec2(22, 0)); comb.pushBack(vec2(0, 0));
    check("comb", comb.data(), uint32_t(comb.size()), 0);
    // 반지름이 흔들리는 별 모양 여럿(결정적 의사 난수).
    uint32_t seed = 12345u;
    for (uint32_t shape = 0; shape < 20; ++shape) {
        const uint32_t n = 5 + shape * 7;
        yr::Array<vec2> blob;
        for (uint32_t i = 0; i < n; ++i) {
            seed = seed * 1664525u + 1013904223u;
            const float r = 3.0f + float(seed >> 8) / float(1u << 24) * 7.0f;
            const float a = 6.2831853f * float(i) / float(n);
            blob.pushBack(vec2(r * std::cos(a), r * std::sin(a)));
        }
        char name[16];
        std::snprintf(name, sizeof(name), "blob%u", shape);
        check(name, blob.data(), n, 0);
    }

    // 실패·빈 쪽.
    {
        yr::Array<uint32_t> out, work;
        expect(yr::detail::triangulatePolygon(tri, 2, 0, out, work) && out.size() == 0, "점 둘: 빈 true");
        const vec2 line[4] = { vec2(0, 0), vec2(1, 1), vec2(2, 2), vec2(3, 3) };
        expect(yr::detail::triangulatePolygon(line, 4, 0, out, work) && out.size() == 0, "넓이 0: 빈 true");
        out.pushBack(5u);
        const vec2 bad[4] = { vec2(0, 0), vec2(std::nanf(""), 0), vec2(1, 1), vec2(0, 1) };
        expect(!yr::detail::triangulatePolygon(bad, 4, 0, out, work) && out.size() == 1 && out[0] == 5u, "NaN: false·되돌림");
    }

    if (failures) { std::printf("triangulate: %d failure(s)\n", failures); return 1; }
    std::printf("triangulate: all passed\n");
    return 0;
}
