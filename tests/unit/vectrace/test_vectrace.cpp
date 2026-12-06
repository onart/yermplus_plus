// 벡터 트레이스 핵심(spec-43 VT) CPU 단위 시험. 입력은 모두 코드로 그립니다(저장소 견본 그림 없음 — 축 9).
//   test_vectrace          윤곽(사각·구멍·대각 8-연결·가장자리·빈 그림·뒤집기·문턱·알파·작은 얼룩), 계단 다각형 왕복(래스터가 원본과 같음),
//                          원 맞춤 오차(3차·2차)·이음매 매끄러움, 모서리(사각형·기운 막대·마름모·돌린 사각형은 직선 넷), D 꼴(곧은 변 + 원호), 래스터 면적, 결정성·SVG 해시 고정값,
//                          원본 ↔ 다시 래스터한 것 차(허용 차·허용 픽셀 수), 오류 길
//   test_vectrace perf     4096² 합성 그림 한 장 따기·래스터 시간(기본 시험에서 뺌)
// YR_STOP_FIRST 가 있으면 첫 실패에서 멈춥니다(돌연변이 시험).

#include "yr_vectrace.h"
#include "../../../src/core/yr_string.h"
#include "../../../src/core/yr_time.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using yr::Array;
using yr::String;
using yr::SegmentKind;
using yr::TraceContour;
using yr::TraceParams;
using yr::TracePoint;
using yr::TraceResult;
using yr::TraceSegment;
using yr::VectorTracer;

static long g_checks = 0;
static long g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---------------------------------------------------------------- 그림 만들기

/// 흰 바탕 RGBA8 그림. ink 0(흰)~255(검정).
struct Canvas {
    uint32_t w = 0;
    uint32_t h = 0;
    Array<uint8_t> rgba;

    Canvas(uint32_t width, uint32_t height) : w(width), h(height) {
        rgba.resize(size_t(w) * h * 4, uint8_t(255));
    }
    void ink(uint32_t x, uint32_t y, uint32_t v) {
        uint8_t* p = rgba.data() + (size_t(y) * w + x) * 4;
        p[0] = p[1] = p[2] = uint8_t(255 - v);
        p[3] = 255;
    }
    uint32_t inkAt(uint32_t x, uint32_t y) const { return 255u - rgba[(size_t(y) * w + x) * 4]; }
    void rect(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
        for (uint32_t y = y0; y < y1; ++y) { for (uint32_t x = x0; x < x1; ++x) { ink(x, y, 255); } }
    }
};

/// 합성 도형(안이면 true): 원판(구멍 하나), 사각, 기운 막대. 좌표는 원본 픽셀.
struct Scene {
    double cx = 0, cy = 0, r = 0, holeR = 0;
    double rx0 = 0, ry0 = 0, rx1 = 0, ry1 = 0;
    double bx0 = 0, by0 = 0, bx1 = 0, by1 = 0, bHalf = 0;
    bool inside(double x, double y) const {
        const double dx = x - cx, dy = y - cy;
        const double d2 = dx * dx + dy * dy;
        if (d2 <= r * r && d2 >= holeR * holeR) { return true; }
        if (x >= rx0 && x <= rx1 && y >= ry0 && y <= ry1) { return true; }
        if (bHalf > 0) {
            const double vx = bx1 - bx0, vy = by1 - by0;
            const double len2 = vx * vx + vy * vy;
            const double t = ((x - bx0) * vx + (y - by0) * vy) / len2;
            if (t >= 0 && t <= 1) {
                const double px = bx0 + vx * t - x, py = by0 + vy * t - y;
                if (px * px + py * py <= bHalf * bHalf) { return true; }
            }
        }
        return false;
    }
};

/// 픽셀마다 8×8 표본으로 덮인 비율을 잉크로(안티에일리어싱 원본).
static void drawScene(const Scene& s, double scale, Canvas* c) {
    for (uint32_t y = 0; y < c->h; ++y) {
        for (uint32_t x = 0; x < c->w; ++x) {
            int hits = 0;
            for (int sy = 0; sy < 8; ++sy) {
                for (int sx = 0; sx < 8; ++sx) {
                    if (s.inside((x + (sx + 0.5) / 8.0) / scale, (y + (sy + 0.5) / 8.0) / scale)) { ++hits; }
                }
            }
            c->ink(x, y, uint32_t(hits * 255 / 64));
        }
    }
}

static uint64_t fnv1a(const char* p, size_t n) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < n; ++i) { h = (h ^ uint8_t(p[i])) * 0x100000001B3ull; }
    return h;
}

static size_t segmentCount(const TraceResult& r) {
    size_t n = 0;
    for (size_t i = 0; i < r.contours.size(); ++i) { n += r.contours[i].segments.size(); }
    return n;
}

/// 구간 위 점(t 0~1). 시작점 (sx, sy).
static void evalSegment(const TraceSegment& g, double sx, double sy, double t, double* x, double* y) {
    const double m = 1.0 - t;
    if (g.kind == SegmentKind::CUBIC) {
        *x = m * m * m * sx + 3 * m * m * t * g.c1.x + 3 * m * t * t * g.c2.x + t * t * t * g.end.x;
        *y = m * m * m * sy + 3 * m * m * t * g.c1.y + 3 * m * t * t * g.c2.y + t * t * t * g.end.y;
    }
    else if (g.kind == SegmentKind::QUAD) {
        *x = m * m * sx + 2 * m * t * g.c1.x + t * t * g.end.x;
        *y = m * m * sy + 2 * m * t * g.c1.y + t * t * g.end.y;
    }
    else {
        *x = m * sx + t * g.end.x;
        *y = m * sy + t * g.end.y;
    }
}

/// 윤곽을 잘게 펴서 신발끈 면적(부호 있음).
static double flatArea(const TraceContour& c) {
    double area2 = 0;
    double px = c.start.x, py = c.start.y;
    for (size_t i = 0; i < c.segments.size(); ++i) {
        const double sx = px, sy = py;
        for (int k = 1; k <= 256; ++k) {
            double x = 0, y = 0;
            evalSegment(c.segments[i], sx, sy, k / 256.0, &x, &y);
            area2 += px * y - x * py;
            px = x;
            py = y;
        }
    }
    return area2 * 0.5;
}

// ---------------------------------------------------------------- 시험

static void testContours() {
    VectorTracer tracer;
    TraceResult r;
    TraceParams line;
    line.curve = SegmentKind::LINE;
    line.minArea = 0;

    // 사각 5×5: 윤곽 하나, 꼭짓점 넷, 면적 25, 바깥.
    {
        Canvas c(10, 8);
        c.rect(2, 1, 7, 6);
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, line, &r));
        CHECK(r.contours.size() == 1);
        if (r.contours.size() == 1) {
            const TraceContour& k = r.contours[0];
            CHECK(k.segments.size() == 4);
            CHECK(k.area == 25.0);
            CHECK(!k.hole);
            float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
            for (size_t i = 0; i < k.segments.size(); ++i) {
                const float x = k.segments[i].end.x, y = k.segments[i].end.y;
                minX = x < minX ? x : minX; maxX = x > maxX ? x : maxX;
                minY = y < minY ? y : minY; maxY = y > maxY ? y : maxY;
            }
            CHECK(minX == 2 && maxX == 7 && minY == 1 && maxY == 6);
            CHECK(k.segments.back().end.x == k.start.x && k.segments.back().end.y == k.start.y);
        }
        CHECK(r.width == 10 && r.height == 8);
    }
    // 구멍: 9×9 에서 가운데 3×3 이 빔 → 바깥 81, 구멍 −9, 면적 합 = 전경 픽셀 수.
    {
        Canvas c(11, 11);
        c.rect(1, 1, 10, 10);
        for (uint32_t y = 4; y < 7; ++y) { for (uint32_t x = 4; x < 7; ++x) { c.ink(x, y, 0); } }
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, line, &r));
        CHECK(r.contours.size() == 2);
        double sum = 0;
        int holes = 0;
        for (size_t i = 0; i < r.contours.size(); ++i) {
            sum += r.contours[i].area;
            holes += r.contours[i].hole ? 1 : 0;
            CHECK(r.contours[i].hole == (r.contours[i].area < 0));
        }
        CHECK(sum == 72.0);
        CHECK(holes == 1);
    }
    // 대각으로만 닿는 두 픽셀은 하나(8-연결), 면적 2.
    {
        Canvas c(4, 4);
        c.ink(1, 1, 255);
        c.ink(2, 2, 255);
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, line, &r));
        CHECK(r.contours.size() == 1);
        if (r.contours.size() == 1) { CHECK(r.contours[0].area == 2.0); }
        // 반대 대각(배경이 대각으로 닿음)도 전경 쪽은 하나.
        Canvas d(4, 4);
        d.ink(2, 1, 255);
        d.ink(1, 2, 255);
        CHECK(tracer.trace(d.rgba.data(), d.w, d.h, line, &r));
        CHECK(r.contours.size() == 1);
    }
    // 그림 전체가 전경(가장자리에 닿음) → 하나, 면적 = 전체. 빈 그림 → 윤곽 없음(성공).
    {
        Canvas c(5, 4);
        c.rect(0, 0, 5, 4);
        TraceParams p = line;
        p.threshold = 128;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        CHECK(r.contours.size() == 1);
        if (r.contours.size() == 1) { CHECK(r.contours[0].area == 20.0); }
        Canvas e(5, 4);
        CHECK(tracer.trace(e.rgba.data(), e.w, e.h, p, &r));
        CHECK(r.contours.empty());
    }
    // 뒤집기: 검은 바탕 흰 사각 → 흰 사각이 전경.
    {
        Canvas c(10, 8);
        c.rect(0, 0, 10, 8);
        for (uint32_t y = 2; y < 5; ++y) { for (uint32_t x = 3; x < 7; ++x) { c.ink(x, y, 0); } }
        TraceParams p = line;
        p.invert = true;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        CHECK(r.contours.size() == 1);
        if (r.contours.size() == 1) { CHECK(r.contours[0].area == 12.0 && !r.contours[0].hole); }
    }
    // 문턱: 밝기 100 픽셀은 문턱 90 에서 배경, 110 에서 전경(문턱보다 어두우면 전경).
    {
        Canvas c(6, 6);
        c.rect(1, 1, 4, 4);
        for (uint32_t y = 1; y < 4; ++y) { for (uint32_t x = 1; x < 4; ++x) { c.ink(x, y, 155); } }
        TraceParams p = line;
        p.threshold = 100;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        CHECK(r.contours.empty());
        CHECK(r.threshold == 100);
        p.threshold = 101;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        CHECK(r.contours.size() == 1);
    }
    // 알파: 완전 투명한 검정은 흰 바탕 → 배경, 불투명 검정만 전경.
    {
        Canvas c(6, 6);
        for (size_t i = 0; i < c.rgba.size(); i += 4) { c.rgba[i] = c.rgba[i + 1] = c.rgba[i + 2] = 0; c.rgba[i + 3] = 0; }
        uint8_t* q = c.rgba.data() + (size_t(2) * 6 + 2) * 4;
        q[3] = 255;
        TraceParams p = line;
        p.threshold = 128;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        CHECK(r.contours.size() == 1);
        if (r.contours.size() == 1) { CHECK(r.contours[0].area == 1.0); }
    }
    // 작은 얼룩: 면적 1 은 minArea 2 에서 버림, 1 에서 남김. 자동(smooth 0.5 → 16)이면 4×4 는 남고 3×3 은 버림.
    {
        Canvas c(20, 8);
        c.ink(1, 1, 255);
        c.rect(5, 2, 9, 6);    // 16
        c.rect(12, 2, 15, 5);  // 9
        TraceParams p = line;
        p.minArea = 2;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        CHECK(r.contours.size() == 2);
        p.minArea = 1;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        CHECK(r.contours.size() == 3);
        p.minArea = -1;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        CHECK(r.contours.size() == 1);
    }
    // Otsu: 두 값(0·255)만 있으면 평지 가운데(128).
    {
        Canvas c(8, 8);
        c.rect(2, 2, 6, 6);
        TraceParams p = line;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        CHECK(r.threshold == 128);
    }
}

static void testLineRoundTrip() {
    // 시드 고정 무작위 이진 그림 → 계단 다각형 → 1배 래스터는 원본과 바이트로 같고, 2배는 블록마다 같음.
    Canvas c(64, 48);
    uint32_t seed = 12345u;
    size_t fg = 0;
    for (uint32_t y = 0; y < c.h; ++y) {
        for (uint32_t x = 0; x < c.w; ++x) {
            seed = seed * 1664525u + 1013904223u;
            if ((seed >> 24) < 100) { c.ink(x, y, 255); ++fg; }
        }
    }
    VectorTracer tracer;
    TraceResult r;
    TraceParams p;
    p.curve = SegmentKind::LINE;
    p.minArea = 0;
    CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
    double area = 0;
    for (size_t i = 0; i < r.contours.size(); ++i) { area += r.contours[i].area; }
    CHECK(area == double(fg));
    Array<uint8_t> cov;
    CHECK(r.rasterize(c.w, c.h, &cov));
    size_t bad = 0;
    for (uint32_t y = 0; y < c.h; ++y) {
        for (uint32_t x = 0; x < c.w; ++x) { bad += cov[size_t(y) * c.w + x] != c.inkAt(x, y) ? 1 : 0; }
    }
    CHECK(bad == 0);
    CHECK(r.rasterize(c.w * 2, c.h * 2, &cov));
    bad = 0;
    for (uint32_t y = 0; y < c.h * 2; ++y) {
        for (uint32_t x = 0; x < c.w * 2; ++x) { bad += cov[size_t(y) * c.w * 2 + x] != c.inkAt(x / 2, y / 2) ? 1 : 0; }
    }
    CHECK(bad == 0);
}

static void testCircleFit() {
    // 반지름 40 원판(가운데가 픽셀 격자에 맞지 않게), 8×8 표본 안티에일리어싱.
    Scene s;
    s.cx = 50.3; s.cy = 49.7; s.r = 40;
    Canvas c(100, 100);
    drawScene(s, 1.0, &c);
    VectorTracer tracer;
    TraceResult r;
    // 매끄러움 0(맞춤 허용 0.2)·0.5(0.5) × 3차·2차. 반지름 오차 ≤ 맞춤 허용 + 0.15(표본 자체의 흔들림·다듬기 몫).
    for (int mode = 0; mode < 4; ++mode) {
        TraceParams p;
        p.curve = (mode & 1) == 0 ? SegmentKind::CUBIC : SegmentKind::QUAD;
        p.smooth = mode < 2 ? 0.0f : 0.5f;
        const double fitTol = mode < 2 ? 0.2 : 0.5;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        CHECK(r.contours.size() == 1);
        if (r.contours.size() != 1) { continue; }
        const TraceContour& k = r.contours[0];
        const size_t n = k.segments.size();
        CHECK(n >= 4 && n <= ((mode & 1) == 0 ? 24u : 64u));
        double worst = 0;
        double worstKink = 0;
        double px = k.start.x, py = k.start.y;
        for (size_t i = 0; i < n; ++i) {
            const TraceSegment& g = k.segments[i];
            CHECK(g.kind == p.curve);
            for (int t = 0; t <= 32; ++t) {
                double x = 0, y = 0;
                evalSegment(g, px, py, t / 32.0, &x, &y);
                const double e = std::fabs(std::sqrt((x - s.cx) * (x - s.cx) + (y - s.cy) * (y - s.cy)) - s.r);
                worst = e > worst ? e : worst;
            }
            // 이음매: 이 구간 끝 방향과 다음 구간 시작 방향의 각(모서리 없는 닫힌 곡선이라 모두 매끄러워야 함).
            const TraceSegment& nx = k.segments[(i + 1) % n];
            const double inX = g.end.x - (g.kind == SegmentKind::CUBIC ? g.c2.x : g.c1.x);
            const double inY = g.end.y - (g.kind == SegmentKind::CUBIC ? g.c2.y : g.c1.y);
            const double outX = nx.c1.x - g.end.x;
            const double outY = nx.c1.y - g.end.y;
            const double kink = std::fabs(std::atan2(inX * outY - inY * outX, inX * outX + inY * outY)) * 180.0 / 3.14159265358979;
            worstKink = kink > worstKink ? kink : worstKink;
            px = g.end.x;
            py = g.end.y;
        }
        const double areaErr = flatArea(k) / (3.14159265358979 * 80.0) - 20.0;   // 넓이 차를 둘레로 나눈 평균 반지름 차
        std::printf("circle smooth %.1f %s: %zu segments, radius error max %.3f px, mean %.3f px, kink max %.2f deg\n",
                    double(p.smooth), (mode & 1) == 0 ? "cubic" : "quad", n, worst, areaErr, worstKink);
        // 다듬을 때(0.5)는 다듬기가 원을 안으로 당기지 않아야(표본 간격을 고르게) 허용 오차 거의 그대로.
        CHECK(worst <= fitTol + (p.smooth > 0 ? 0.05 : 0.15));
        CHECK(worstKink <= 1.0);
        CHECK(std::fabs(areaErr) <= 0.15);
    }
}

static void testCorners() {
    // 큰 사각형은 곡선 모드에서도 직선 넷, 꼭짓점은 정확히 픽셀 모서리.
    Canvas c(60, 40);
    c.rect(10, 8, 50, 32);
    VectorTracer tracer;
    TraceResult r;
    for (int mode = 0; mode < 2; ++mode) {
        TraceParams p;
        p.curve = mode == 0 ? SegmentKind::CUBIC : SegmentKind::QUAD;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        CHECK(r.contours.size() == 1);
        if (r.contours.size() != 1) { continue; }
        const TraceContour& k = r.contours[0];
        CHECK(k.segments.size() == 4);
        int hits = 0;
        for (size_t i = 0; i < k.segments.size(); ++i) {
            const TraceSegment& g = k.segments[i];
            CHECK(g.kind == SegmentKind::LINE);
            const float x = g.end.x, y = g.end.y;
            hits += ((x == 10 || x == 50) && (y == 8 || y == 32)) ? 1 : 0;
        }
        CHECK(hits == 4);
    }
    // 기운 막대(두 값·안티에일리어싱, 얕은 두 값)·마름모(두 값): 매끄러움 0 과 0.5 모두 직선 넷, 꼭짓점은 참 모서리 가까이.
    // 두 값 그림은 회색으로 픽셀 아래 자리를 못 잡아 계단 가운데점이 ±0.5 흔들립니다(직선 판정 하한 0.75 가 받아 줌).
    {
        // 막대 둘: 가파른(기울기 2) 것과 얕은(0.37 — 계단 4·1·3·1 꼴, 가운데점이 직선에서 0.3~0.5 벗어남) 것.
        Scene bars[2];
        bars[0].bx0 = 12; bars[0].by0 = 70; bars[0].bx1 = 44; bars[0].by1 = 6; bars[0].bHalf = 5.5;
        bars[1].bx0 = 8; bars[1].by0 = 60; bars[1].bx1 = 72; bars[1].by1 = 36.32; bars[1].bHalf = 5;
        for (int shape = 0; shape < 4; ++shape) {
            const Scene& bar = bars[shape == 3 ? 1 : 0];
            const double vx = bar.bx1 - bar.bx0, vy = bar.by1 - bar.by0, l = std::sqrt(vx * vx + vy * vy);
            const double nx = -vy / l * bar.bHalf, ny = vx / l * bar.bHalf;
            Canvas b(80, 80);
            double tipX[4], tipY[4];
            if (shape != 1) {
                if (shape != 2) {
                    for (uint32_t y = 0; y < b.h; ++y) { for (uint32_t x = 0; x < b.w; ++x) { if (bar.inside(x + 0.5, y + 0.5)) { b.ink(x, y, 255); } } }
                }
                else { drawScene(bar, 1.0, &b); }
                tipX[0] = bar.bx0 + nx; tipY[0] = bar.by0 + ny; tipX[1] = bar.bx0 - nx; tipY[1] = bar.by0 - ny;
                tipX[2] = bar.bx1 + nx; tipY[2] = bar.by1 + ny; tipX[3] = bar.bx1 - nx; tipY[3] = bar.by1 - ny;
            }
            else {
                const double cx = 32, cy = 40, rr = 24;   // |x − cx| + |y − cy| ≤ rr, 꼭짓점이 픽셀 모서리에
                for (uint32_t y = 0; y < b.h; ++y) {
                    for (uint32_t x = 0; x < b.w; ++x) { if (std::fabs(x + 0.5 - cx) + std::fabs(y + 0.5 - cy) <= rr) { b.ink(x, y, 255); } }
                }
                tipX[0] = cx; tipY[0] = cy - rr; tipX[1] = cx + rr; tipY[1] = cy; tipX[2] = cx; tipY[2] = cy + rr; tipX[3] = cx - rr; tipY[3] = cy;
            }
            for (int si = 0; si < 2; ++si) {
                TraceParams p;
                p.smooth = si == 0 ? 0.0f : 0.5f;
                CHECK(tracer.trace(b.rgba.data(), b.w, b.h, p, &r));
                CHECK(r.contours.size() == 1);
                if (r.contours.size() != 1) { continue; }
                const TraceContour& k = r.contours[0];
                double worst = 0;
                int lines = 0;
                for (size_t i = 0; i < k.segments.size(); ++i) {
                    const TraceSegment& g = k.segments[i];
                    lines += g.kind == SegmentKind::LINE ? 1 : 0;
                    double best = 1e9;
                    for (int t = 0; t < 4; ++t) {
                        const double dx = g.end.x - tipX[t], dy = g.end.y - tipY[t];
                        const double d = std::sqrt(dx * dx + dy * dy);
                        best = d < best ? d : best;
                    }
                    worst = best > worst ? best : worst;
                }
                static const char* const kNames[4] = { "binary bar", "binary diamond", "aa bar", "binary shallow bar" };
                std::printf("%s s%.1f: %zu segments, %d lines, corner off %.3f\n", kNames[shape], double(p.smooth), k.segments.size(), lines, worst);
                CHECK(k.segments.size() == 4);
                CHECK(lines == 4);
                CHECK(worst <= (shape == 2 ? 0.25 : 1.0));
            }
        }
    }
    // 돌린 직사각형(두 값, 28 × 16): 모서리마다 꺾임이 큰 표본이 둘 이상 이웃해도 모서리는 하나(같은 각이면 앞의 것),
    // 바로잡은 모서리 둘레의 깎인 점을 버려야 변이 곧은 선 하나로 닫힘.
    {
        static const double kCase[2][3] = { { 15, 0, 0 }, { 12, 0.75, 0.39 } };   // 각(도), 가운데 옮김 x·y
        for (int ci = 0; ci < 2; ++ci) {
            Canvas b(48, 48);
            const double an = kCase[ci][0] * 3.14159265358979323846 / 180.0;
            const double ca = std::cos(an), sa = std::sin(an);
            const double cx = 24 + kCase[ci][1], cy = 24 + kCase[ci][2], hw = 14, hh = 8;
            for (uint32_t y = 0; y < b.h; ++y) {
                for (uint32_t x = 0; x < b.w; ++x) {
                    const double px = x + 0.5 - cx, py = y + 0.5 - cy;
                    const double u = px * ca + py * sa, v = -px * sa + py * ca;
                    if (std::fabs(u) <= hw && std::fabs(v) <= hh) { b.ink(x, y, 255); }
                }
            }
            TraceParams p;
            p.smooth = 0;
            CHECK(tracer.trace(b.rgba.data(), b.w, b.h, p, &r));
            CHECK(r.contours.size() == 1);
            if (r.contours.size() != 1) { continue; }
            const TraceContour& k = r.contours[0];
            std::printf("rotated rect %.0f: %zu segments\n", kCase[ci][0], k.segments.size());
            CHECK(k.segments.size() == 4);
            for (size_t i = 0; i < k.segments.size(); ++i) {
                const TraceSegment& g = k.segments[i];
                CHECK(g.kind == SegmentKind::LINE);
                double best = 1e9;
                for (int t = 0; t < 4; ++t) {
                    const double su = (t & 1) ? hw : -hw, sv = (t & 2) ? hh : -hh;
                    const double dx = g.end.x - (cx + su * ca - sv * sa), dy = g.end.y - (cy + su * sa + sv * ca);
                    const double d = std::sqrt(dx * dx + dy * dy);
                    best = d < best ? d : best;
                }
                CHECK(best <= 1.0);
            }
        }
    }
    // 모서리 문턱을 180 도로 올리면 모서리가 없어 곡선이 됨(직선만으로 닫히지 않음).
    TraceParams p;
    p.cornerAngle = 180;
    CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
    CHECK(r.contours.size() == 1);
    if (r.contours.size() == 1) {
        int curves = 0;
        for (size_t i = 0; i < r.contours[0].segments.size(); ++i) { curves += r.contours[0].segments[i].kind == SegmentKind::CUBIC ? 1 : 0; }
        CHECK(curves > 0);
    }
}

static void testRotatedRectSweep() {
    // 돌린 직사각형 훑기: 크기 셋 × 각 0~87°(3° 간격) × 가운데 옮김 넷 × 두 값·안티에일리어싱, 매끄러움 0·0.5·1 마다
    // 직선 넷(꼭짓점이 참 모서리에서 1 픽셀 안)인 비율. 두 값 래스터가 깎은 모서리도 모서리로 잡혀야 함.
    VectorTracer tracer;
    TraceResult r;
    static const double kSize[3][2] = { { 14, 8 }, { 9, 9 }, { 5, 12 } };
    int good[3][2] = { { 0, 0 }, { 0, 0 }, { 0, 0 } };   // [매끄러움][두 값·aa]
    int goodSize[3][3] = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } };   // [매끄러움][크기]
    int total[3][2] = { { 0, 0 }, { 0, 0 }, { 0, 0 } };
    Canvas b(48, 48);
    for (int sz = 0; sz < 3; ++sz) {
        for (int ang = 0; ang < 90; ang += 3) {
            for (int off = 0; off < 4; ++off) {
                for (int aa = 0; aa < 2; ++aa) {
                    const double an = ang * 3.14159265358979323846 / 180.0;
                    const double ca = std::cos(an), sa = std::sin(an);
                    const double cx = 24 + off * 0.25, cy = 24 + off * 0.13, hw = kSize[sz][0], hh = kSize[sz][1];
                    const int ns = aa ? 8 : 1;
                    for (uint32_t y = 0; y < b.h; ++y) {
                        for (uint32_t x = 0; x < b.w; ++x) {
                            int hits = 0;
                            for (int sy = 0; sy < ns; ++sy) {
                                for (int sx = 0; sx < ns; ++sx) {
                                    const double px = x + (sx + 0.5) / ns - cx, py = y + (sy + 0.5) / ns - cy;
                                    const double u = px * ca + py * sa, v = -px * sa + py * ca;
                                    hits += (std::fabs(u) <= hw && std::fabs(v) <= hh) ? 1 : 0;
                                }
                            }
                            b.ink(x, y, uint32_t(hits * 255 / (ns * ns)));
                        }
                    }
                    for (int si = 0; si < 3; ++si) {
                        TraceParams p;
                        p.smooth = float(si) * 0.5f;
                        CHECK(tracer.trace(b.rgba.data(), b.w, b.h, p, &r));
                        ++total[si][aa];
                        if (r.contours.size() != 1 || r.contours[0].segments.size() != 4) { continue; }
                        bool ok = true;
                        for (size_t i = 0; i < 4; ++i) {
                            const TraceSegment& g = r.contours[0].segments[i];
                            double best = 1e9;
                            for (int t = 0; t < 4; ++t) {
                                const double su = (t & 1) ? hw : -hw, sv = (t & 2) ? hh : -hh;
                                const double dx = g.end.x - (cx + su * ca - sv * sa), dy = g.end.y - (cy + su * sa + sv * ca);
                                const double d = std::sqrt(dx * dx + dy * dy);
                                best = d < best ? d : best;
                            }
                            ok = ok && g.kind == SegmentKind::LINE && best <= 1.0;
                        }
                        good[si][aa] += ok ? 1 : 0;
                        goodSize[si][sz] += ok ? 1 : 0;
                    }
                }
            }
        }
    }
    for (int si = 0; si < 3; ++si) {
        for (int aa = 0; aa < 2; ++aa) {
            std::printf("rect sweep s%.1f %s: %d / %d four lines\n", si * 0.5, aa ? "aa" : "binary", good[si][aa], total[si][aa]);
        }
        std::printf("rect sweep s%.1f by size 28x16 / 18x18 / 10x24: %d / %d / %d of 240\n", si * 0.5, goodSize[si][0], goodSize[si][1], goodSize[si][2]);
        // 회귀 문턱(2026-12-05 값 바로 아래): 먼 각을 넣기 전 1.0 은 두 값 86·aa 58 이었음.
        // 1.0 의 남은 실패는 거의 10 × 24(짧은 변 10 픽셀이 먼 각이 보는 앞뒤 10 픽셀보다 짧음).
        static const int kMin[3][2] = { { 310, 335 }, { 325, 345 }, { 255, 255 } };
        CHECK(good[si][0] >= kMin[si][0]);
        CHECK(good[si][1] >= kMin[si][1]);
    }
}

static void testLineMeetsArc() {
    // D 꼴(원의 왼쪽을 세로 직선으로 자름): 곧은 변은 줄 하나뿐인 긴 계단 줄 — 짧은 줄과 만나는 꼭짓점도 표본으로 넣어야
    // 모서리가 짧은 줄 가운데점(1 픽셀 옆)에 잡히지 않고 곧은 변이 LINE 하나가 됨. 곡선의 조절점은 도형 둘레 2 픽셀 안
    // (곧은 점들에 맞춘 최소제곱이 접선 길이를 현의 수십 배로 늘이는 것 막음 — 모서리를 끈 경우도).
    VectorTracer tracer;
    TraceResult r;
    for (int ri = 0; ri < 2; ++ri) {
        const double cx = 40, cy = 40, rad = ri == 0 ? 20 : 25;
        const double cutX = cx - (ri == 0 ? 6 : 8);   // 정수 — 두 값 그림의 곧은 변이 픽셀 경계에
        const double halfY = std::sqrt(rad * rad - (cx - cutX) * (cx - cutX));
        for (int aa = 0; aa < 2; ++aa) {
            Canvas c(80, 80);
            for (uint32_t y = 0; y < c.h; ++y) {
                for (uint32_t x = 0; x < c.w; ++x) {
                    const int ns = aa ? 8 : 1;
                    int hits = 0;
                    for (int sy = 0; sy < ns; ++sy) {
                        for (int sx = 0; sx < ns; ++sx) {
                            const double px = x + (sx + 0.5) / ns, py = y + (sy + 0.5) / ns;
                            const double dx = px - cx, dy = py - cy;
                            hits += (dx * dx + dy * dy <= rad * rad && px >= cutX) ? 1 : 0;
                        }
                    }
                    c.ink(x, y, uint32_t(hits * 255 / (ns * ns)));
                }
            }
            for (int mode = 0; mode < 4; ++mode) {
                TraceParams p;
                p.smooth = (mode & 1) ? 0.5f : 0.0f;
                const bool noCorner = (mode & 2) != 0;
                if (noCorner) { p.cornerAngle = 180; }
                CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
                CHECK(r.contours.size() == 1);
                if (r.contours.size() != 1) { continue; }
                const TraceContour& k = r.contours[0];
                int lines = 0;
                int curves = 0;
                double lineOff = 0;
                double ctrlOut = 0;
                float px = k.start.x, py = k.start.y;
                for (size_t i = 0; i < k.segments.size(); ++i) {
                    const TraceSegment& g = k.segments[i];
                    if (g.kind == SegmentKind::LINE) {
                        ++lines;
                        const double e0 = std::fabs(px - cutX) + std::fabs(std::fabs(py - cy) - halfY);
                        const double e1 = std::fabs(g.end.x - cutX) + std::fabs(std::fabs(g.end.y - cy) - halfY);
                        lineOff = e0 > lineOff ? e0 : lineOff;
                        lineOff = e1 > lineOff ? e1 : lineOff;
                    }
                    else {
                        ++curves;
                        const float q[4] = { g.c1.x, g.c1.y, g.c2.x, g.c2.y };
                        for (int t = 0; t < 4; ++t) {
                            const double lo = (t & 1) ? cy - rad - 2 : cutX - 2;
                            const double hi = (t & 1) ? cy + rad + 2 : cx + rad + 2;
                            const double out = q[t] < lo ? lo - q[t] : (q[t] > hi ? q[t] - hi : 0);
                            ctrlOut = out > ctrlOut ? out : ctrlOut;
                        }
                    }
                    px = g.end.x;
                    py = g.end.y;
                }
                std::printf("D r%.0f aa%d s%.1f%s: %d lines, %d curves, line end off %.3f, control out %.3f\n",
                            rad, aa, double(p.smooth), noCorner ? " no-corner" : "", lines, curves, lineOff, ctrlOut);
                CHECK(ctrlOut == 0);
                if (noCorner) { continue; }
                CHECK(lines == 1);
                CHECK(curves >= 2);
                CHECK(lineOff <= 0.6);
            }
        }
    }
}

static void testRasterArea() {
    VectorTracer tracer;
    TraceResult r;
    // 구멍 난 계단 다각형: 덮인 합 = 전경 픽셀 × 255(nonzero, 구멍은 반대 방향).
    {
        Canvas c(11, 11);
        c.rect(1, 1, 10, 10);
        for (uint32_t y = 4; y < 7; ++y) { for (uint32_t x = 4; x < 7; ++x) { c.ink(x, y, 0); } }
        TraceParams p;
        p.curve = SegmentKind::LINE;
        p.minArea = 0;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        Array<uint8_t> cov;
        CHECK(r.rasterize(11, 11, &cov));
        uint64_t sum = 0;
        for (size_t i = 0; i < cov.size(); ++i) { sum += cov[i]; }
        CHECK(sum == 72u * 255u);
    }
    // 원(곡선): 덮인 합 ≈ 곡선 면적(8비트 반올림·펴기 오차 안), 2배는 4배.
    {
        Scene s;
        s.cx = 32.4; s.cy = 30.1; s.r = 22;
        Canvas c(64, 64);
        drawScene(s, 1.0, &c);
        TraceParams p;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        CHECK(r.contours.size() == 1);
        if (r.contours.size() == 1) {
            const double exact = flatArea(r.contours[0]);
            Array<uint8_t> cov;
            CHECK(r.rasterize(64, 64, &cov));
            double sum = 0;
            for (size_t i = 0; i < cov.size(); ++i) { sum += cov[i] / 255.0; }
            std::printf("raster area: exact %.3f, 1x %.3f\n", exact, sum);
            CHECK(std::fabs(sum - exact) <= exact * 0.002);
            CHECK(r.rasterize(128, 128, &cov));
            sum = 0;
            for (size_t i = 0; i < cov.size(); ++i) { sum += cov[i] / 255.0; }
            CHECK(std::fabs(sum - exact * 4.0) <= exact * 4.0 * 0.002);
            // 가로·세로 다른 배율: 넓이도 그 곱만큼.
            CHECK(r.rasterize(128, 64, &cov));
            sum = 0;
            for (size_t i = 0; i < cov.size(); ++i) { sum += cov[i] / 255.0; }
            CHECK(std::fabs(sum - exact * 2.0) <= exact * 2.0 * 0.002);
        }
    }
    // 그림 밖으로 나간 윤곽(가장자리 전경을 크게 맞춰 조절점이 밖에 있을 수 있음)도 안쪽 면적은 맞음: 전부 전경 → 전부 덮임.
    {
        Canvas c(16, 12);
        c.rect(0, 0, 16, 12);
        TraceParams p;
        p.threshold = 128;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        Array<uint8_t> cov;
        CHECK(r.rasterize(16, 12, &cov));
        size_t full = 0;
        for (size_t i = 0; i < cov.size(); ++i) { full += cov[i] == 255 ? 1 : 0; }
        CHECK(full == cov.size());
    }
}

static void compositeScene(Scene* s);

/// flatten: 윤곽마다 꺾은선 하나, 넓이·방향이 곡선과 맞고, 꼭짓점이 곡선 위, 현이 곡선에서 tolerance 안.
static void testFlatten() {
    Scene s;
    compositeScene(&s);
    Canvas c(160, 100);
    drawScene(s, 1.0, &c);
    VectorTracer tracer;
    TraceResult r;
    Array<TracePoint> pts;
    Array<uint32_t> ends;
    for (int mode = 0; mode < 3; ++mode) {
        TraceParams p;
        p.curve = mode == 0 ? SegmentKind::CUBIC : (mode == 1 ? SegmentKind::QUAD : SegmentKind::LINE);
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        const float tols[2] = { 0.25f, 0.02f };
        for (int ti = 0; ti < 2; ++ti) {
            const float tol = tols[ti];
            r.flatten(tol, &pts, &ends);
            CHECK(ends.size() == r.contours.size());
            if (ends.size() != r.contours.size()) { continue; }
            CHECK(ends.size() == 0 || ends[ends.size() - 1] == pts.size());
            double worstChord = 0;
            for (size_t ci = 0; ci < r.contours.size(); ++ci) {
                const TraceContour& con = r.contours[ci];
                const uint32_t b0 = ci == 0 ? 0 : ends[ci - 1];
                const uint32_t b1 = ends[ci];
                CHECK(b1 >= b0 + 3);
                if (b1 < b0 + 3) { continue; }
                CHECK(pts[b0].x == con.start.x && pts[b0].y == con.start.y);
                // LINE 은 구간마다 꼭짓점 하나(닫는 점 뺌).
                if (p.curve == SegmentKind::LINE) { CHECK(b1 - b0 == con.segments.size()); }
                double area2 = 0;
                for (uint32_t i = b0; i < b1; ++i) {
                    const TracePoint& u = pts[i];
                    const TracePoint& v = pts[i + 1 == b1 ? b0 : i + 1];
                    area2 += double(u.x) * v.y - double(v.x) * u.y;
                }
                const double exact = flatArea(con);
                // 현이 곡선 안쪽을 깎는 넓이 ≤ 둘레 × tol 쯤. 방향(부호)은 같아야 함.
                double perim = 0;
                for (uint32_t i = b0; i < b1; ++i) {
                    const TracePoint& u = pts[i];
                    const TracePoint& v = pts[i + 1 == b1 ? b0 : i + 1];
                    perim += std::sqrt(double(v.x - u.x) * (v.x - u.x) + double(v.y - u.y) * (v.y - u.y));
                }
                CHECK((area2 > 0) == (exact > 0));
                CHECK(std::fabs(area2 * 0.5 - exact) <= perim * tol + 0.01);
                // 구간마다 곡선의 촘촘한 표본이 그 구간을 편 꺾은선에서 tol 안(곡선 위 표본 → 가장 가까운 현).
                uint32_t k = b0;
                double px = con.start.x, py = con.start.y;
                for (size_t si = 0; si < con.segments.size(); ++si) {
                    const TraceSegment& g = con.segments[si];
                    const double sx = px, sy = py;
                    // 이 구간의 꼭짓점 범위: k ~ 끝점(다음 구간 시작, 마지막이면 b0).
                    uint32_t kEnd = k;
                    while (kEnd + 1 < b1 && !(pts[kEnd + 1].x == g.end.x && pts[kEnd + 1].y == g.end.y)) { ++kEnd; }
                    ++kEnd;
                    for (int t = 0; t <= 64; ++t) {
                        double x = 0, y = 0;
                        evalSegment(g, sx, sy, t / 64.0, &x, &y);
                        double best = 1e30;
                        for (uint32_t i = k; i < kEnd; ++i) {
                            const TracePoint& u = pts[i];
                            const TracePoint& v = pts[i + 1 >= b1 ? b0 : i + 1];
                            const double ex = double(v.x) - u.x, ey = double(v.y) - u.y;
                            const double l2 = ex * ex + ey * ey;
                            double w = l2 > 0 ? ((x - u.x) * ex + (y - u.y) * ey) / l2 : 0;
                            w = w < 0 ? 0 : (w > 1 ? 1 : w);
                            const double dx = u.x + ex * w - x, dy = u.y + ey * w - y;
                            const double d = std::sqrt(dx * dx + dy * dy);
                            best = d < best ? d : best;
                        }
                        worstChord = best > worstChord ? best : worstChord;
                    }
                    k = kEnd;
                    px = g.end.x;
                    py = g.end.y;
                }
            }
            std::printf("flatten %s tol %.2f: %u points, worst %.4f\n", p.curve == SegmentKind::CUBIC ? "cubic" : (p.curve == SegmentKind::QUAD ? "quad" : "line"), tol, unsigned(pts.size()), worstChord);
            CHECK(worstChord <= tol + 1e-3);
        }
    }
    // 빈 결과: 둘 다 빔.
    TraceResult empty;
    empty.flatten(0.1f, &pts, &ends);
    CHECK(pts.size() == 0 && ends.size() == 0);
}

/// 합성 견본(원판 + 구멍·사각·기운 막대) 160×100.
static void compositeScene(Scene* s) {
    s->cx = 48.6; s->cy = 50.2; s->r = 34; s->holeR = 13;
    s->rx0 = 92; s->ry0 = 14; s->rx1 = 108; s->ry1 = 86;
    s->bx0 = 118; s->by0 = 84; s->bx1 = 150; s->by1 = 18; s->bHalf = 5.5;
}

/// 나눠 따기(begin·step·done): 한 단위씩 나눈 결과가 trace 와 같은 바이트, 매개변수를 바꿔(끝난 뒤·중간에 멈춘 뒤) 다시 begin 해 남긴 단계를
/// 다시 써도 처음부터 딴 것과 같고, 같은 포인터의 그림 내용을 바꾸면 reset 뒤 같음.
/// flatten 범위: 이어 붙이면 전체와 같고, 범위 밖은 잘림.
static void testFlattenRange() {
    Scene s;
    compositeScene(&s);
    Canvas c(160, 100);
    drawScene(s, 1.0, &c);
    VectorTracer t;
    TraceResult r;
    TraceParams p;
    CHECK(t.trace(c.rgba.data(), c.w, c.h, p, &r));
    const uint32_t n = uint32_t(r.contours.size());
    CHECK(n >= 3);
    Array<TracePoint> all, part;
    Array<uint32_t> allEnds, partEnds;
    r.flatten(0.1f, &all, &allEnds);
    for (uint32_t first = 0; first <= n; ++first) {
        for (uint32_t count = 0; count <= n + 1; ++count) {
            r.flatten(0.1f, first, count, &part, &partEnds);
            const uint32_t last = first + count < n ? first + count : n;
            CHECK(partEnds.size() == last - first);
            const uint32_t a0 = first == 0 ? 0 : allEnds[first - 1];
            const uint32_t a1 = last == 0 ? 0 : allEnds[last - 1];
            CHECK(part.size() == a1 - a0);
            bool same = part.size() == a1 - a0;
            for (uint32_t i = 0; same && i < part.size(); ++i) { same = part[i].x == all[a0 + i].x && part[i].y == all[a0 + i].y; }
            CHECK(same);
            bool endsOk = true;
            for (uint32_t i = 0; i < partEnds.size(); ++i) { endsOk = endsOk && partEnds[i] == allEnds[first + i] - a0; }
            CHECK(endsOk);
        }
    }
    r.flatten(0.1f, n + 5, 3, &part, &partEnds);
    CHECK(part.empty() && partEnds.empty());
}

static void testSteps() {
    Scene s;
    compositeScene(&s);
    Canvas c(160, 100);
    drawScene(s, 1.0, &c);
    Canvas big(320, 200);
    drawScene(s, 2.0, &big);

    // 같은 매개변수 묶음: 문턱·뒤집기·매끄러움·곡선 꼴을 섞음(앞뒤로 이으면 다시 쓰는 단계가 모두 나옴).
    TraceParams ps[7];
    ps[1].smooth = 0.9f;
    ps[2].curve = SegmentKind::QUAD;
    ps[3].curve = SegmentKind::LINE;
    ps[3].smooth = 0.2f;
    ps[4].threshold = 90;
    ps[5].invert = true;
    ps[6].minArea = 400;
    ps[6].fitTolerance = 1.5f;
    const uint32_t P = 7;

    String want[2][7];
    const Canvas* imgs[2] = { &c, &big };
    for (uint32_t im = 0; im < 2; ++im) {
        for (uint32_t i = 0; i < P; ++i) {
            VectorTracer t;
            TraceResult r;
            CHECK(t.trace(imgs[im]->rgba.data(), imgs[im]->w, imgs[im]->h, ps[i], &r));
            r.writeSvg(&want[im][i]);
        }
    }

    // 1. 한 단위씩 끝까지: 같은 바이트, 단계가 실제로 나뉨(걸음 수 > 윤곽 수 + 줄 수).
    for (uint32_t im = 0; im < 2; ++im) {
        for (uint32_t i = 0; i < P; ++i) {
            VectorTracer t;
            TraceResult r;
            CHECK(t.begin(imgs[im]->rgba.data(), imgs[im]->w, imgs[im]->h, ps[i], &r));
            CHECK(!t.done());
            uint32_t steps = 0;
            while (!t.done() && steps < 100000) {
                CHECK(t.step(0));
                ++steps;
            }
            CHECK(t.done());
            CHECK(steps > imgs[im]->h);
            String got;
            r.writeSvg(&got);
            CHECK(got == want[im][i]);
        }
    }

    // 2. 한 tracer 로 매개변수를 차례로 바꿈: 끝난 뒤 다시 begin(남긴 단계), 그리고 k 단위에서 멈춘 뒤 다음 매개변수로 begin.
    const uint32_t stops[] = { 0, 1, 3, 7, 12, 20, 40, 80, 150, 400 };
    for (uint32_t im = 0; im < 2; ++im) {
        const Canvas& g = *imgs[im];
        for (uint32_t stop : stops) {
            VectorTracer t;
            TraceResult r;
            for (uint32_t round = 0; round < 2; ++round) {
                for (uint32_t i = 0; i < P; ++i) {
                    CHECK(t.begin(g.rgba.data(), g.w, g.h, ps[i], &r));
                    // 다음 매개변수로 넘어가기 전 stop 단위만 하고 멈춤(round 1) — round 0 은 끝까지.
                    if (round == 1) {
                        for (uint32_t k = 0; k < stop && !t.done(); ++k) { CHECK(t.step(0)); }
                        const uint32_t j = (i + 1) % P;
                        CHECK(t.begin(g.rgba.data(), g.w, g.h, ps[j], &r));
                        while (!t.done()) { CHECK(t.step(0)); }
                        String got;
                        r.writeSvg(&got);
                        CHECK(got == want[im][j]);
                        continue;
                    }
                    while (!t.done()) { CHECK(t.step(stop % 2 ? 0u : UINT32_MAX)); }   // 한 단위씩 또는 한 번에(시간에 매이지 않게 — 검사 수가 늘 같음)
                    String got;
                    r.writeSvg(&got);
                    CHECK(got == want[im][i]);
                }
            }
        }
    }

    // 3. 다른 그림(다른 포인터·크기)으로 넘어가면 처음부터, 같은 포인터의 내용을 바꾸면 reset 뒤 같음.
    {
        VectorTracer t;
        TraceResult r;
        CHECK(t.begin(c.rgba.data(), c.w, c.h, ps[0], &r));
        for (uint32_t k = 0; k < 30; ++k) { CHECK(t.step(0)); }
        CHECK(t.begin(big.rgba.data(), big.w, big.h, ps[0], &r));
        while (!t.done()) { CHECK(t.step(0)); }
        String got;
        r.writeSvg(&got);
        CHECK(got == want[1][0]);

        Canvas same(160, 100);
        drawScene(s, 1.0, &same);
        CHECK(t.begin(same.rgba.data(), same.w, same.h, ps[1], &r));
        while (!t.done()) { CHECK(t.step(0)); }
        r.writeSvg(&got);
        CHECK(got == want[0][1]);
        // 같은 버퍼에 큰 그림의 왼쪽 위만 옮겨 그림 → reset 없이는 낡은 단계를 쓸 수 있으니 reset.
        Canvas other(160, 100);
        other.rect(10, 10, 70, 60);
        std::memcpy(same.rgba.data(), other.rgba.data(), other.rgba.size());
        VectorTracer fresh;
        TraceResult want2;
        CHECK(fresh.trace(other.rgba.data(), other.w, other.h, ps[1], &want2));
        String w2;
        want2.writeSvg(&w2);
        t.reset();
        CHECK(t.done());
        CHECK(t.begin(same.rgba.data(), same.w, same.h, ps[1], &r));
        while (!t.done()) { CHECK(t.step(0)); }
        r.writeSvg(&got);
        CHECK(got == w2);
    }

    // 4. 잘못된 크기: begin false, 곧 done.
    {
        VectorTracer t;
        TraceResult r;
        CHECK(!t.begin(c.rgba.data(), 0, c.h, ps[0], &r));
        CHECK(t.done());
        CHECK(t.step(0));
        CHECK(r.contours.empty());
    }
}

static void testDeterminismAndDiff() {
    Scene s;
    compositeScene(&s);
    Canvas c(160, 100);
    drawScene(s, 1.0, &c);
    VectorTracer tracer;
    TraceResult r;
    yr::String a, b;
    // 매끄러움 0·0.5 × 3차·2차. 해시는 아래 출력에서 고정(VT1d, win MSVC).
    const uint64_t expected[4] = { 0x0dbfa0b2b3cad757ull, 0xfab8ccfa53a71d60ull, 0x1897fc93d75b70afull, 0xf7e8585b95f13313ull };
    for (int mode = 0; mode < 4; ++mode) {
        TraceParams p;
        p.curve = (mode & 1) == 0 ? SegmentKind::CUBIC : SegmentKind::QUAD;
        p.smooth = mode < 2 ? 0.0f : 0.5f;
        const char* label = mode == 0 ? "s0 cubic" : (mode == 1 ? "s0 quad" : (mode == 2 ? "s0.5 cubic" : "s0.5 quad"));
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r));
        r.writeSvg(&a);
        // 다른 매개변수로 한 번 딴 뒤(작업 버퍼 재사용) 다시 따도 같은 바이트.
        TraceParams other;
        other.smooth = 0.9f;
        TraceResult r2;
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, other, &r2));
        CHECK(tracer.trace(c.rgba.data(), c.w, c.h, p, &r2));
        r2.writeSvg(&b);
        CHECK(a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size()) == 0);
        const uint64_t h = fnv1a(a.data(), a.size());
        std::printf("composite %s: %zu contours, %zu segments, svg %zu bytes, hash %016llx\n",
                    label, r.contours.size(), segmentCount(r), a.size(), (unsigned long long)h);
        CHECK(r.contours.size() == 4);   // 원판 바깥·구멍·사각·막대
        CHECK(h == expected[mode]);

        // 원본 ↔ 다시 래스터: 픽셀 잉크 차가 tol(맞춤 허용 오차만큼의 덮임 차 + 1/8 픽셀)을 넘는 수 ≤ allow.
        Array<uint8_t> cov;
        CHECK(r.rasterize(c.w, c.h, &cov));
        const uint32_t tol = mode < 2 ? 83u : 160u;
        size_t over = 0;
        uint32_t maxDiff = 0;
        for (uint32_t y = 0; y < c.h; ++y) {
            for (uint32_t x = 0; x < c.w; ++x) {
                const int d = int(cov[size_t(y) * c.w + x]) - int(c.inkAt(x, y));
                const uint32_t ad = uint32_t(d < 0 ? -d : d);
                maxDiff = ad > maxDiff ? ad : maxDiff;
                over += ad > tol ? 1 : 0;
            }
        }
        std::printf("composite %s round trip: max diff %u, over %u: %zu px\n", label, maxDiff, tol, over);
        if (std::getenv("VT_DUMP") != nullptr) {
            // 눈으로 볼 때: 원본·다시 래스터·SVG 를 지금 폴더에(PGM).
            char name[64];
            std::snprintf(name, sizeof(name), "vt_dump_%d.pgm", mode);
            FILE* fp = std::fopen(name, "wb");
            std::fprintf(fp, "P5 %u %u 255\n", c.w, c.h * 2);
            for (uint32_t y = 0; y < c.h; ++y) { for (uint32_t x = 0; x < c.w; ++x) { std::fputc(int(255 - c.inkAt(x, y)), fp); } }
            for (size_t i = 0; i < cov.size(); ++i) { std::fputc(255 - cov[i], fp); }
            std::fclose(fp);
            std::snprintf(name, sizeof(name), "vt_dump_%d.svg", mode);
            fp = std::fopen(name, "wb");
            std::fwrite(a.data(), 1, a.size(), fp);
            std::fclose(fp);
        }
        CHECK(over <= 20);
    }
    // SVG 꼴: 머리·viewBox·nonzero·닫힘, 수에 지수 표기·로캘 쉼표 없음.
    CHECK(std::strncmp(a.data(), "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"160\" height=\"100\" viewBox=\"0 0 160 100\">", 86) == 0);
    CHECK(std::strstr(a.cStr(), "fill-rule=\"nonzero\"") != nullptr);
    CHECK(std::strstr(a.cStr(), "e+") == nullptr && std::strstr(a.cStr(), ",") == nullptr);
    // 수 쓰기: 0.005 반올림·음수·끝 0 빼기.
    {
        TraceResult t;
        t.width = 4;
        t.height = 4;
        TraceContour& k = t.contours.emplaceBack();
        k.start.x = -1.5f; k.start.y = 2.0f;
        TraceSegment& g = k.segments.emplaceBack();
        g.kind = SegmentKind::CUBIC;
        g.c1.x = 0.104f; g.c1.y = 3.996f; g.c2.x = 10.25f; g.c2.y = -0.004f;
        g.end.x = -1.5f; g.end.y = 2.0f;
        yr::String out;
        t.writeSvg(&out);
        CHECK(std::strstr(out.cStr(), "d=\"M-1.5 2C0.1 4 10.25 0 -1.5 2Z\"") != nullptr);
    }
}

static void testErrors() {
    VectorTracer tracer;
    TraceResult r;
    TraceParams p;
    uint8_t px[4] = { 0, 0, 0, 255 };
    CHECK(!tracer.trace(px, 0, 1, p, &r));
    CHECK(!tracer.trace(px, 1, 0, p, &r));
    CHECK(!tracer.trace(nullptr, 1, 1, p, &r));
    CHECK(!tracer.trace(px, 20000, 1, p, &r));   // 크기 검사는 읽기 전
    CHECK(r.contours.empty());
    CHECK(tracer.trace(px, 1, 1, p, &r));
    Array<uint8_t> cov;
    CHECK(!r.rasterize(0, 4, &cov));
    CHECK(!r.rasterize(40000, 4, &cov));
    CHECK(r.rasterize(3, 3, &cov));
}

static void perf() {
    // 4096² 견본: 합성 장면을 25.6 배로 키운 것을 4×4 바둑판으로(윤곽이 많음).
    Scene s;
    compositeScene(&s);
    Canvas c(4096, 4096);
    for (uint32_t y = 0; y < c.h; ++y) {
        for (uint32_t x = 0; x < c.w; ++x) {
            const double lx = double(x % 1024) / 6.4, ly = double(y % 1024) / 10.24;
            c.ink(x, y, s.inside(lx, ly) ? 255 : 0);
        }
    }
    VectorTracer tracer;
    TraceResult r;
    TraceParams p;
    yr::String svg;
    Array<uint8_t> cov;
    for (int round = 0; round < 3; ++round) {
        const yr::TimePoint t0 = yr::TimePoint::now();
        tracer.trace(c.rgba.data(), c.w, c.h, p, &r);
        const yr::TimePoint t1 = yr::TimePoint::now();
        r.writeSvg(&svg);
        const yr::TimePoint t2 = yr::TimePoint::now();
        r.rasterize(c.w, c.h, &cov);
        const yr::TimePoint t3 = yr::TimePoint::now();
        std::printf("perf 4096^2 round %d: trace %.1f ms, svg %.1f ms (%zu bytes), raster %.1f ms; %zu contours %zu segments\n", round,
                    (t1 - t0).seconds() * 1000.0, (t2 - t1).seconds() * 1000.0, svg.size(), (t3 - t2).seconds() * 1000.0,
                    r.contours.size(), segmentCount(r));
    }
}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "perf") == 0) {
        perf();
        return 0;
    }
    testContours();
    testLineRoundTrip();
    testCircleFit();
    testCorners();
    testLineMeetsArc();
    testRotatedRectSweep();
    testRasterArea();
    testFlatten();
    testFlattenRange();
    testSteps();
    testDeterminismAndDiff();
    testErrors();
    std::printf("%s: %ld checks, %ld failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
