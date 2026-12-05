// 시드 결정적 표본(spec-39 X) CPU 단위 시험.
//   test_random          같은 시드 같은 열·복사·건너뛰기·쪼개기, below, 분포 넷의 카이제곱(고정 시드라 결정적, p < 0.001 임계),
//                        경계·잘못된 인자(알림 셈), SampleStream, 이산 열 해시 고정값(플랫폼 대조 — spec-39 축 5·7)
// 알림(YR_DEBUG_ALERT)은 디버그 빌드(NDEBUG 없음)에서 창이 없으면 로그만 남기고 계속하므로 debugAlertCount 로 셉니다.

#include "yr_random.h"
#include "../../../src/core/yr_log.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using yr::Distribution;
using yr::Rng;
using yr::SampleMode;
using yr::SampleStream;

static long g_checks = 0;
static long g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static long alerts() { return long(yr::debugAlertCount()); }
#if defined(NDEBUG)
#   define ALERTS_EXPECTED(n) 0
#else
#   define ALERTS_EXPECTED(n) (n)
#endif

// ---------------------------------------------------------------- 기준

/// 표준 splitmix64(상태가 γ 씩 늚).
struct RefSplitMix {
    uint64_t s;
    uint64_t next() {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
};

/// 카이제곱 p = 0.001 임계값(Wilson–Hilferty, z = 3.0902).
static double chiCritical(int df) {
    const double k = double(df);
    const double t = 1.0 - 2.0 / (9.0 * k) + 3.0902 * std::sqrt(2.0 / (9.0 * k));
    return k * t * t * t;
}

/// 관측·기대 칸들의 카이제곱(기대 0 칸은 관측도 0 이어야 함 — 아니면 무한).
static double chiSquare(const long* observed, const double* expected, int bins) {
    double chi = 0.0;
    for (int i = 0; i < bins; ++i) {
        if (expected[i] <= 0.0) { if (observed[i] != 0) { return 1e300; } continue; }
        const double d = double(observed[i]) - expected[i];
        chi += d * d / expected[i];
    }
    return chi;
}

static double normalCdf(double x) { return 0.5 * std::erfc(-x / std::sqrt(2.0)); }

static uint64_t fnv64(uint64_t h, uint32_t v) {
    for (int i = 0; i < 4; ++i) { h ^= (v >> (8 * i)) & 0xFFu; h *= 0x100000001B3ull; }
    return h;
}

// ---------------------------------------------------------------- Rng

static void testRng() {
    // 표준 splitmix64 와 같은 열(알려진 값: 씨앗 1234567 의 첫 값)
    {
        Rng r(1234567);
        CHECK(r.next() == 6457827717110365317ull);
        CHECK(r.next() == 3203168211198807973ull);
    }
    const uint64_t seeds[] = { 0ull, 1ull, 42ull, 0xFFFFFFFFFFFFFFFFull, 0x123456789ABCDEFull };
    for (uint64_t seed : seeds) {
        Rng r(seed);
        RefSplitMix ref{ seed };
        bool same = true;
        for (int i = 0; i < 10000; ++i) { if (r.next() != ref.next()) { same = false; } }
        CHECK(same);
        CHECK(r.position() == 10000u);
        CHECK(r.key() == seed);
    }
    // 기본 생성 = 씨앗 0
    { Rng a, b(0); CHECK(a == b); CHECK(a.next() == b.next()); }
    // 복사하면 그 지점부터 같은 열, 하나만 나아가면 달라짐
    {
        Rng a(99);
        for (int i = 0; i < 137; ++i) { a.next(); }
        Rng b = a;
        CHECK(a == b);
        bool same = true;
        for (int i = 0; i < 1000; ++i) { if (a.next() != b.next()) { same = false; } }
        CHECK(same);
        b.next();
        CHECK(a != b);
        CHECK(!(a == b));
    }
    // seek(n): 다음 값이 n 번째(0 부터)
    {
        Rng a(7);
        uint64_t values[300];
        for (int i = 0; i < 300; ++i) { values[i] = a.next(); }
        const uint64_t at[] = { 0u, 1u, 2u, 150u, 299u };
        for (uint64_t n : at) {
            Rng b(7);
            b.next(); b.next(); b.next();
            b.seek(n);
            CHECK(b.position() == n);
            CHECK(b.next() == values[n]);
            CHECK(b.position() == n + 1u);
        }
        // 아주 먼 곳: 기준 상태를 직접 계산(상태 = 씨앗 + n·γ)
        Rng c(7);
        c.seek(1000000000000ull);
        RefSplitMix ref{ 7ull + 1000000000000ull * Rng::GAMMA };
        CHECK(c.next() == ref.next());
    }
    // split: 결정적, 위치와 무관, 스트림마다·부모와 다름
    {
        Rng a(5);
        Rng s1 = a.split(1);
        for (int i = 0; i < 10; ++i) { a.next(); }
        Rng s1b = a.split(1);
        CHECK(s1 == s1b);
        CHECK(s1.position() == 0u);
        Rng s2 = a.split(2);
        CHECK(s1.key() != s2.key());
        CHECK(s1.key() != a.key());
        CHECK(Rng(6).split(1).key() != s1.key());
        CHECK(s1.next() != s2.next());
        // 하위 스트림 1000 개의 첫 값 위 4 비트가 고름(카이제곱 16 칸)
        long counts[16] = {};
        for (uint64_t k = 0; k < 16000; ++k) { Rng s = a.split(k); ++counts[s.next() >> 60]; }
        double expected[16];
        for (int i = 0; i < 16; ++i) { expected[i] = 1000.0; }
        CHECK(chiSquare(counts, expected, 16) < chiCritical(15));
        // 이웃 스트림의 같은 자리 값이 겹치지 않음(열쇠가 섞였는지 — γ 배수로 밀린 열쇠면 첫 값들이 서로 같아짐)
        Rng p = a.split(100), q = a.split(101);
        uint64_t pv[64], qv[64];
        for (int i = 0; i < 64; ++i) { pv[i] = p.next(); qv[i] = q.next(); }
        int overlap = 0;
        for (int i = 0; i < 64; ++i) { for (int j = 0; j < 64; ++j) { if (pv[i] == qv[j]) { ++overlap; } } }
        CHECK(overlap == 0);
    }
    // nextU32 = 위 32 비트, nextDouble01 = 위 53 비트
    {
        Rng a(11), b(11), c(11);
        const uint64_t v = a.next();
        CHECK(b.nextU32() == uint32_t(v >> 32));
        const double d = c.nextDouble01();
        CHECK(d == double(v >> 11) / 9007199254740992.0);
        CHECK(d >= 0.0 && d < 1.0);
    }
}

static void testBelow() {
    Rng r(2024);
    CHECK(r.below(0) == 0u);
    CHECK(r.below(1) == 0u);
    // 작은 n: 7 칸 카이제곱
    {
        long counts[7] = {};
        bool inRange = true;
        for (int i = 0; i < 700000; ++i) { const uint32_t v = r.below(7); if (v >= 7) { inRange = false; } else { ++counts[v]; } }
        CHECK(inRange);
        double expected[7];
        for (int i = 0; i < 7; ++i) { expected[i] = 100000.0; }
        CHECK(chiSquare(counts, expected, 7) < chiCritical(6));
    }
    // 큰 n = 3·2^30: 거절이 없으면 곱하기-시프트가 값마다 1 번 또는 2 번 걸려 3 의 배수가 두 배(2^32 mod n = 2^30)
    {
        const uint32_t n = 3u << 30;
        long counts[3] = {};
        long parity[2] = {};
        long mod3[3] = {};
        bool inRange = true;
        for (int i = 0; i < 600000; ++i) {
            const uint32_t v = r.below(n);
            if (v >= n) { inRange = false; continue; }
            ++counts[v >> 30];
            ++parity[v & 1u];
            ++mod3[v % 3u];   // 거절이 없으면 3 의 배수가 두 배로 나옴
        }
        CHECK(inRange);
        const double e3[3] = { 200000.0, 200000.0, 200000.0 };
        CHECK(chiSquare(counts, e3, 3) < chiCritical(2));
        const double e2[2] = { 300000.0, 300000.0 };
        CHECK(chiSquare(parity, e2, 2) < chiCritical(1));
        CHECK(chiSquare(mod3, e3, 3) < chiCritical(2));
    }
    // 거절 경로의 결정성: 같은 씨앗 같은 열
    {
        Rng a(3), b(3);
        bool same = true;
        for (int i = 0; i < 10000; ++i) { if (a.below(0xC0000001u) != b.below(0xC0000001u)) { same = false; } }
        CHECK(same);
        CHECK(a == b);
    }
}

// ---------------------------------------------------------------- 분포

static void testUniform() {
    const long before = alerts();
    const Distribution d = Distribution::uniform(-2.0f, 3.0f);
    CHECK(d.valid());
    CHECK(d.kind() == yr::DistributionKind::UNIFORM);
    CHECK(!d.discrete());
    CHECK(d.count() == 0u);
    CHECK(d.quantile(0.0) == -2.0f);
    CHECK(d.quantile(0.5) == 0.5f);
    CHECK(d.quantile(0.9999999999999999) < 3.0f);   // 위 끝은 열림
    CHECK(d.quantile(0.9999999999999999) == std::nextafter(3.0f, -2.0f));
    CHECK(d.quantile(1.0) == std::nextafter(3.0f, -2.0f));   // u = 1 도 b 아래
    // 64 칸 카이제곱
    SampleStream<float> s(&d, SampleMode::INDEPENDENT, 77u);
    const int bins = 64, n = 640000;
    long counts[64] = {};
    bool inRange = true;
    for (int i = 0; i < n; ++i) {
        const float v = s.next();
        if (!(v >= -2.0f && v < 3.0f)) { inRange = false; continue; }
        int b = int((double(v) + 2.0) / 5.0 * bins);
        if (b >= bins) { b = bins - 1; }
        ++counts[b];
    }
    CHECK(inRange);
    double expected[64];
    for (int i = 0; i < bins; ++i) { expected[i] = double(n) / bins; }
    CHECK(chiSquare(counts, expected, bins) < chiCritical(bins - 1));
    // a == b 는 늘 a
    const Distribution point = Distribution::uniform(4.5f, 4.5f);
    CHECK(point.valid());
    CHECK(point.quantile(0.0) == 4.5f && point.quantile(0.7) == 4.5f && point.quantile(0.9999999999999999) == 4.5f);
    CHECK(alerts() == before);
}

static void testNormal() {
    const long before = alerts();
    const Distribution d = Distribution::normal(10.0f, 2.0f);
    CHECK(d.valid());
    CHECK(d.kind() == yr::DistributionKind::NORMAL);
    CHECK(std::fabs(d.quantile(0.5) - 10.0f) < 1e-5f);
    CHECK(std::fabs(d.quantile(0.8413447460685429) - 12.0f) < 1e-4f);   // Φ(1)
    CHECK(std::fabs(d.quantile(0.0227501319481792) - 6.0f) < 1e-4f);    // Φ(−2), 아래 꼬리 경로
    CHECK(std::fabs(d.quantile(0.9986501019683699) - 16.0f) < 1e-3f);   // Φ(3), 위 꼬리 경로
    CHECK(std::isfinite(d.quantile(0.0)) && d.quantile(0.0) < 10.0f - 2.0f * 8.0f);   // u = 0 도 유한(끝을 2^−53 으로 막음)
    CHECK(std::isfinite(d.quantile(0.9999999999999999)) && d.quantile(0.9999999999999999) > 10.0f + 2.0f * 7.0f);
    CHECK(d.quantile(1.0) == d.quantile(0.9999999999999999));   // u = 1 은 1 − 2^−53 으로
    // 대칭
    CHECK(std::fabs((d.quantile(0.1) - 10.0f) + (d.quantile(0.9) - 10.0f)) < 1e-4f);
    CHECK(std::fabs((d.quantile(0.01) - 10.0f) + (d.quantile(0.99) - 10.0f)) < 1e-4f);
    // 같은 확률 64 칸 카이제곱(칸 경계는 기준 CDF 로)
    SampleStream<float> s(&d, SampleMode::INDEPENDENT, 31337u);
    const int bins = 64, n = 640000;
    long counts[64] = {};
    double sum = 0.0, sum2 = 0.0;
    for (int i = 0; i < n; ++i) {
        const float v = s.next();
        sum += v; sum2 += double(v) * v;
        int b = int(normalCdf((double(v) - 10.0) / 2.0) * bins);
        if (b >= bins) { b = bins - 1; }
        if (b < 0) { b = 0; }
        ++counts[b];
    }
    double expected[64];
    for (int i = 0; i < bins; ++i) { expected[i] = double(n) / bins; }
    CHECK(chiSquare(counts, expected, bins) < chiCritical(bins - 1));
    const double mean = sum / n, sd = std::sqrt(sum2 / n - mean * mean);
    CHECK(std::fabs(mean - 10.0) < 0.02);
    CHECK(std::fabs(sd - 2.0) < 0.02);
    // sd = 0 은 늘 평균
    const Distribution fixed = Distribution::normal(-1.5f, 0.0f);
    CHECK(fixed.valid() && fixed.quantile(0.3) == -1.5f && fixed.quantile(0.0) == -1.5f);
    CHECK(alerts() == before);
}

static void testWeighted() {
    const long before = alerts();
    // 0 무게(가운데·끝)가 섞인 가중
    const float w[6] = { 1.0f, 0.0f, 3.0f, 0.5f, 2.5f, 0.0f };
    const Distribution d = Distribution::weighted(w, 6);
    CHECK(d.valid());
    CHECK(d.discrete());
    CHECK(d.kind() == yr::DistributionKind::WEIGHTED);
    CHECK(d.count() == 6u);
    // 문턱: 합 7 → 1/7·2^32, 4/7·2^32, 4.5/7·2^32, 1·2^32
    CHECK(d.pick(0u) == 0u);
    CHECK(d.pick(613566755u) == 0u);    // ⌊2^32/7⌋ = 613566756 → 그 값부터 번호 2(번호 1 은 0 무게)
    CHECK(d.pick(613566756u) == 2u);
    CHECK(d.pick(2454267025u) == 2u);   // ⌊4·2^32/7⌋ = 2454267026
    CHECK(d.pick(2454267026u) == 3u);
    CHECK(d.pick(2761050403u) == 3u);   // ⌊4.5·2^32/7⌋ = 2761050404
    CHECK(d.pick(2761050404u) == 4u);
    CHECK(d.pick(0xFFFFFFFFu) == 4u);   // 끝 0 무게는 안 나옴
    SampleStream<uint32_t> s(&d, SampleMode::INDEPENDENT, 4242u);
    const int n = 700000;
    long counts[6] = {};
    for (int i = 0; i < n; ++i) { const uint32_t v = s.next(); if (v < 6) { ++counts[v]; } }
    CHECK(counts[0] + counts[1] + counts[2] + counts[3] + counts[4] + counts[5] == n);
    CHECK(counts[1] == 0 && counts[5] == 0);
    double expected[6];
    for (int i = 0; i < 6; ++i) { expected[i] = double(n) * w[i] / 7.0; }
    CHECK(chiSquare(counts, expected, 6) < chiCritical(3));   // 0 무게 둘은 자유도에서 뺌
    // 하나뿐인 무게, 첫 무게 0
    const float one = 2.0f;
    const Distribution single = Distribution::weighted(&one, 1);
    CHECK(single.valid() && single.count() == 1u && single.pick(0u) == 0u && single.pick(0xFFFFFFFFu) == 0u);
    const float firstZero[3] = { 0.0f, 1.0f, 1.0f };
    const Distribution fz = Distribution::weighted(firstZero, 3);
    CHECK(fz.pick(0u) == 1u && fz.pick(0x7FFFFFFFu) == 1u && fz.pick(0x80000000u) == 2u && fz.pick(0xFFFFFFFFu) == 2u);
    CHECK(alerts() == before);
}

static void testTable() {
    const long before = alerts();
    // 평평한 밀도 = 균등
    {
        const float x[2] = { 1.0f, 5.0f };
        const float dens[2] = { 3.0f, 3.0f };
        const Distribution d = Distribution::table(x, dens, 2);
        CHECK(d.valid() && d.kind() == yr::DistributionKind::TABLE && !d.discrete() && d.count() == 0u);
        CHECK(d.quantile(0.0) == 1.0f);
        CHECK(std::fabs(d.quantile(0.25) - 2.0f) < 1e-6f);
        CHECK(std::fabs(d.quantile(0.5) - 3.0f) < 1e-6f);
        CHECK(d.quantile(1.0) == 5.0f);   // u = 1 은 표의 끝
    }
    // 오르는 삼각 밀도 0 → 1 on [0, 1]: F(x) = x², 역은 √u
    {
        const float x[2] = { 0.0f, 1.0f };
        const float dens[2] = { 0.0f, 1.0f };
        const Distribution d = Distribution::table(x, dens, 2);
        CHECK(d.valid());
        CHECK(std::fabs(d.quantile(0.25) - 0.5f) < 1e-6f);
        CHECK(std::fabs(d.quantile(0.81) - 0.9f) < 1e-6f);
        CHECK(d.quantile(0.0) == 0.0f);
    }
    // 내리는 밀도 2 → 0 on [0, 1]: F(x) = 2x − x², 역은 1 − √(1 − u)
    {
        const float x[2] = { 0.0f, 1.0f };
        const float dens[2] = { 2.0f, 0.0f };
        const Distribution d = Distribution::table(x, dens, 2);
        CHECK(std::fabs(d.quantile(0.75) - 0.5f) < 1e-6f);
        CHECK(std::fabs(d.quantile(0.19) - 0.1f) < 1e-6f);
    }
    // 밀도 0 구간 경계에 딱 떨어지는 u: 0 구간의 오른쪽 끝(다음 양수 구간의 시작), u = 0 은 앞 0 구간을 건넌 지지 시작
    {
        const float x[4] = { 0.0f, 1.0f, 2.0f, 3.0f };
        const float dens[4] = { 1.0f, 0.0f, 0.0f, 1.0f };   // 넓이 0.5, 0, 0.5
        const Distribution d = Distribution::table(x, dens, 4);
        CHECK(d.quantile(0.5) == 2.0f);
        const float x2[3] = { 0.0f, 1.0f, 2.0f };
        const float lead[3] = { 0.0f, 0.0f, 1.0f };
        const Distribution e = Distribution::table(x2, lead, 3);
        CHECK(e.quantile(0.0) == 1.0f);
    }
    // 여러 구간(가운데 0 밀도 구간 포함): 카이제곱, 칸 경계는 구간 안 CDF 를 직접 적분
    {
        const float x[5] = { 0.0f, 1.0f, 2.0f, 3.0f, 5.0f };
        const float dens[5] = { 1.0f, 2.0f, 0.0f, 0.0f, 1.0f };
        const Distribution d = Distribution::table(x, dens, 5);
        CHECK(d.valid());
        // 넓이: 1.5, 1.0, 0, 1.0 → 3.5
        const auto cdf = [&](double v) {
            double area = 0.0;
            for (int i = 0; i < 4; ++i) {
                const double x0 = x[i], x1 = x[i + 1];
                if (v <= x0) { break; }
                const double e = v < x1 ? v : x1, s = e - x0, m = (double(dens[i + 1]) - dens[i]) / (x1 - x0);
                area += dens[i] * s + 0.5 * m * s * s;
            }
            return area / 3.5;
        };
        SampleStream<float> s(&d, SampleMode::INDEPENDENT, 9001u);
        const int bins = 50, n = 500000;
        long counts[50] = {};
        long inDead = 0;
        for (int i = 0; i < n; ++i) {
            const float v = s.next();
            if (v > 2.0f && v < 3.0f) { ++inDead; }
            int b = int((double(v) / 5.0) * bins);
            if (b >= bins) { b = bins - 1; }
            if (b < 0) { b = 0; }
            ++counts[b];
        }
        CHECK(inDead == 0);   // 밀도 0 구간에는 안 나옴
        double expected[50];
        int df = -1;
        for (int i = 0; i < bins; ++i) {
            expected[i] = (cdf(5.0 * (i + 1) / bins) - cdf(5.0 * i / bins)) * n;
            if (expected[i] > 1e-9) { ++df; } else { expected[i] = 0.0; }
        }
        CHECK(chiSquare(counts, expected, bins) < chiCritical(df));
    }
    CHECK(alerts() == before);
}

static void testInvalid() {
    long before = alerts();
    const float nanv = std::nanf("");
    {
        const Distribution d = Distribution::uniform(2.0f, 1.0f);
        CHECK(!d.valid() && d.quantile(0.5) == 0.0f);
        CHECK(!Distribution::uniform(nanv, 1.0f).valid());
        CHECK(!Distribution::uniform(0.0f, INFINITY).valid());
        CHECK(alerts() - before == ALERTS_EXPECTED(3));
    }
    before = alerts();
    {
        CHECK(!Distribution::normal(0.0f, -1.0f).valid());
        CHECK(!Distribution::normal(nanv, 1.0f).valid());
        const Distribution d = Distribution::normal(INFINITY, 1.0f);
        CHECK(!d.valid() && d.quantile(0.3) == 0.0f);
        CHECK(alerts() - before == ALERTS_EXPECTED(3));
    }
    before = alerts();
    {
        const float neg[2] = { 2.0f, -0.5f };   // 합은 양수
        const float zero[2] = { 0.0f, 0.0f };
        const float bad[2] = { 1.0f, nanv };
        const Distribution a = Distribution::weighted(neg, 2);
        CHECK(!a.valid() && a.discrete() && a.count() == 1u && a.pick(0xFFFFFFFFu) == 0u);
        CHECK(!Distribution::weighted(zero, 2).valid());
        CHECK(!Distribution::weighted(bad, 2).valid());
        CHECK(!Distribution::weighted(nullptr, 2).valid());
        CHECK(!Distribution::weighted(neg, 0).valid());
        CHECK(alerts() - before == ALERTS_EXPECTED(5));
    }
    before = alerts();
    {
        const float x[3] = { 0.0f, 1.0f, 1.0f };     // 엄격히 늘지 않음
        const float x2[3] = { 0.0f, 1.0f, 2.0f };
        const float dens[3] = { 1.0f, 1.0f, 1.0f };
        const float negDens[3] = { 1.0f, -0.5f, 2.0f };   // 넓이는 양수
        const float zeroDens[3] = { 0.0f, 0.0f, 0.0f };
        const Distribution t = Distribution::table(x, dens, 3);
        CHECK(!t.valid() && !t.discrete() && t.quantile(0.5) == 0.0f);
        CHECK(!Distribution::table(x2, negDens, 3).valid());
        CHECK(!Distribution::table(x2, zeroDens, 3).valid());
        CHECK(!Distribution::table(x2, dens, 1).valid());
        CHECK(!Distribution::table(nullptr, dens, 3).valid());
        CHECK(alerts() - before == ALERTS_EXPECTED(5));
    }
    before = alerts();
    {
        // 종류가 맞지 않는 사용: 알림 뒤 0
        const Distribution u = Distribution::uniform(1.0f, 2.0f);
        const float w[2] = { 1.0f, 1.0f };
        const Distribution k = Distribution::weighted(w, 2);
        CHECK(u.pick(5u) == 0u);
        CHECK(k.quantile(0.5) == 0.0f);
        SampleStream<uint32_t> wrongA(&u, SampleMode::INDEPENDENT, 1u);
        SampleStream<float> wrongB(&k, SampleMode::INDEPENDENT, 1u);
        SampleStream<float> none(nullptr, SampleMode::INDEPENDENT, 1u);
        SampleStream<float> badMode(&u, SampleMode(7), 1u);
        CHECK(wrongA.next() == 0u && wrongA.next() == 0u);
        CHECK(wrongB.next() == 0.0f);
        CHECK(none.next() == 0.0f);
        CHECK(badMode.next() == 0.0f);
        CHECK(wrongA.distribution() == nullptr && badMode.distribution() == nullptr);
        CHECK(alerts() - before == ALERTS_EXPECTED(6));
    }
    // 기본 생성 분포: 균등 [0, 0], 알림 없음
    before = alerts();
    {
        const Distribution d;
        CHECK(d.valid() && d.quantile(0.4) == 0.0f);
        CHECK(alerts() == before);
    }
}

// ---------------------------------------------------------------- SampleStream

static void testStream() {
    const Distribution d = Distribution::normal(0.0f, 1.0f);
    // next() = 같은 씨앗 Rng 의 u 를 quantile 에(값마다 Rng 하나)
    {
        SampleStream<float> s(&d, SampleMode::INDEPENDENT, 555u);
        Rng r(555u);
        bool same = true;
        for (int i = 0; i < 1000; ++i) { if (s.next() != d.quantile(r.nextDouble01())) { same = false; } }
        CHECK(same);
        CHECK(s.rng().position() == 1000u);
        CHECK(s.mode() == SampleMode::INDEPENDENT);
        CHECK(s.distribution() == &d);
    }
    // 같은 씨앗·Rng 로 만든 두 스트림은 같은 열, 씨앗이 다르면 다름
    {
        SampleStream<float> a(&d, SampleMode::INDEPENDENT, 8u), b(&d, SampleMode::INDEPENDENT, Rng(8u)), c(&d, SampleMode::INDEPENDENT, 9u);
        bool same = true, differs = false;
        for (int i = 0; i < 500; ++i) { const float va = a.next(); if (va != b.next()) { same = false; } if (va != c.next()) { differs = true; } }
        CHECK(same);
        CHECK(differs);
    }
    // 범위 for: 본 만큼만 꺼냄, break 뒤 이어서 next() 하면 다음 값
    {
        SampleStream<float> s(&d, SampleMode::INDEPENDENT, 21u);
        SampleStream<float> ref(&d, SampleMode::INDEPENDENT, 21u);
        int seen = 0;
        bool same = true;
        for (float v : s) {
            if (v != ref.next()) { same = false; }
            if (++seen == 10) { break; }
        }
        CHECK(same);
        CHECK(s.rng().position() == 10u);
        CHECK(s.next() == ref.next());
    }
    // 복사(되감기): 복사본은 그 지점부터 같은 열, 원본과 독립
    {
        SampleStream<float> s(&d, SampleMode::INDEPENDENT, 3u);
        for (int i = 0; i < 77; ++i) { s.next(); }
        SampleStream<float> saved = s;
        float first[50];
        for (int i = 0; i < 50; ++i) { first[i] = s.next(); }
        bool same = true;
        for (int i = 0; i < 50; ++i) { if (saved.next() != first[i]) { same = false; } }
        CHECK(same);
    }
    // 하위 스트림 Rng 로: 엔티티마다 다른 열, 같은 번호면 같은 열
    {
        const Rng root(1000u);
        SampleStream<float> e1(&d, SampleMode::INDEPENDENT, root.split(1)), e1b(&d, SampleMode::INDEPENDENT, root.split(1)), e2(&d, SampleMode::INDEPENDENT, root.split(2));
        bool same = true, differs = false;
        for (int i = 0; i < 100; ++i) { const float v = e1.next(); if (v != e1b.next()) { same = false; } if (v != e2.next()) { differs = true; } }
        CHECK(same && differs);
    }
    // 이산 범위 for
    {
        const float w[3] = { 1.0f, 1.0f, 1.0f };
        const Distribution k = Distribution::weighted(w, 3);
        SampleStream<uint32_t> s(&k, SampleMode::INDEPENDENT, 12u);
        int seen = 0;
        bool inRange = true;
        for (uint32_t v : s) { if (v >= 3u) { inRange = false; } if (++seen == 100) { break; } }
        CHECK(inRange);
        CHECK(s.rng().position() == 100u);
    }
}

// ---------------------------------------------------------------- SPREAD(뭉침·연속 반복 적음 — spec-39 축 1 ①)

/// 같은 번호가 잇달아 나온 가장 긴 길이.
static int maxRun(const uint32_t* v, int n) {
    int best = 1, run = 1;
    for (int i = 1; i < n; ++i) { run = v[i] == v[i - 1] ? run + 1 : 1; if (run > best) { best = run; } }
    return best;
}

/// 번호 item 이 다시 나오기까지 간격의 분산.
static double gapVariance(const uint32_t* v, int n, uint32_t item) {
    double sum = 0.0, sum2 = 0.0;
    long count = 0;
    int last = -1;
    for (int i = 0; i < n; ++i) {
        if (v[i] != item) { continue; }
        if (last >= 0) { const double g = double(i - last); sum += g; sum2 += g * g; ++count; }
        last = i;
    }
    const double mean = sum / double(count);
    return sum2 / double(count) - mean * mean;
}

static uint32_t g_runs[200000];

static void testSpread() {
    long before = alerts();
    yr::SampleOptions eight;
    CHECK(eight.strata == 8u);
    // 칸 수 8, 같은 무게 8 이면 번호 = 칸(r = s·2^29 + x/8 이고 문턱이 (i+1)·2^29 로 정확): 바퀴마다 칸 순열, 잇단 둘이 같은 칸이 아님
    {
        const float w8[8] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        const Distribution k = Distribution::weighted(w8, 8);
        SampleStream<uint32_t> s(&k, SampleMode::SPREAD, 606u);
        CHECK(s.mode() == SampleMode::SPREAD && s.strata() == 8u);
        bool permutation = true, noRepeat = true, roundsDiffer = false;
        uint32_t previous = 99u, firstRound[8] = {};
        for (int round = 0; round < 2000; ++round) {
            uint32_t seen = 0;
            for (int i = 0; i < 8; ++i) {
                const uint32_t v = s.next();
                if (v >= 8u) { permutation = false; continue; }
                seen |= 1u << v;
                if (v == previous) { noRepeat = false; }
                previous = v;
                if (round == 0) { firstRound[i] = v; }
                else if (v != firstRound[i]) { roundsDiffer = true; }
            }
            if (seen != 0xFFu) { permutation = false; }
        }
        CHECK(permutation);
        CHECK(noRepeat);
        CHECK(roundsDiffer);
        CHECK(s.rng().position() == 16000u);
    }
    // 칸 수 셋(경계 맞바꿈 — 자리 0·1 만)·둘(바퀴 0 순서를 늘 씀 → 칸이 번갈음)·하나(INDEPENDENT 와 같은 열)
    {
        const float w3[3] = { 1.0f, 1.0f, 1.0f };
        const Distribution k3 = Distribution::weighted(w3, 3);
        yr::SampleOptions o3; o3.strata = 3;
        SampleStream<float> u3(nullptr, SampleMode::SPREAD, 1u, o3);   // 아래 알림 셈에 들어감
        (void)u3;
        const Distribution unit = Distribution::uniform(0.0f, 1.0f);
        SampleStream<float> s3(&unit, SampleMode::SPREAD, 77u, o3);
        bool noRepeat = true, perm = true;
        int previous = -1;
        for (int round = 0; round < 5000; ++round) {
            int seen = 0;
            for (int i = 0; i < 3; ++i) {
                const double v = s3.next();
                int b = int(v * 3.0);
                if (b > 2) { b = 2; }
                const double edge = v * 3.0 - double(b);
                if (edge > 1e-6 && edge < 1.0 - 1e-6) {   // 칸 경계에 딱 붙은 float 반올림은 건너뜀
                    if (b == previous) { noRepeat = false; }
                    seen |= 1 << b;
                } else { seen |= 1 << b; }
                previous = b;
            }
            if (seen != 7) { perm = false; }
        }
        CHECK(noRepeat && perm);
        (void)k3;
        yr::SampleOptions o2; o2.strata = 2;
        const float w2[2] = { 1.0f, 1.0f };
        const Distribution k2 = Distribution::weighted(w2, 2);
        SampleStream<uint32_t> s2(&k2, SampleMode::SPREAD, 5u, o2);
        const uint32_t a = s2.next();
        bool alternates = a < 2u;
        for (int i = 1; i < 1000; ++i) { if (s2.next() != ((i & 1) ? 1u - a : a)) { alternates = false; } }
        CHECK(alternates);
        yr::SampleOptions o1; o1.strata = 1;
        const Distribution n01 = Distribution::normal(0.0f, 1.0f);
        SampleStream<float> one(&n01, SampleMode::SPREAD, 41u, o1), indep(&n01, SampleMode::INDEPENDENT, 41u);
        bool same = true;
        for (int i = 0; i < 1000; ++i) { if (one.next() != indep.next()) { same = false; } }
        CHECK(same);
        SampleStream<uint32_t> oneK(&k3, SampleMode::SPREAD, 41u, o1), indepK(&k3, SampleMode::INDEPENDENT, 41u);
        same = true;
        for (int i = 0; i < 1000; ++i) { if (oneK.next() != indepK.next()) { same = false; } }
        CHECK(same);
    }
    CHECK(alerts() - before == ALERTS_EXPECTED(1));   // 위 분포 없는 스트림 하나
    before = alerts();
    // 분포 유지: 정규·가중(무게 고르지 않음, 칸 수 7)·표, 카이제곱(칸 덕에 기대보다 작게 나오는 것은 괜찮음 — 위쪽만 봄)
    {
        const Distribution d = Distribution::normal(-3.0f, 0.5f);
        SampleStream<float> s(&d, SampleMode::SPREAD, 271u);
        const int bins = 64, n = 640000;
        long counts[64] = {};
        for (int i = 0; i < n; ++i) {
            int b = int(normalCdf((double(s.next()) + 3.0) / 0.5) * bins);
            if (b >= bins) { b = bins - 1; }
            if (b < 0) { b = 0; }
            ++counts[b];
        }
        double expected[64];
        for (int i = 0; i < bins; ++i) { expected[i] = double(n) / bins; }
        CHECK(chiSquare(counts, expected, bins) < chiCritical(bins - 1));
    }
    {
        const float w[5] = { 0.3f, 1.0f, 0.0f, 2.2f, 0.5f };
        const Distribution k = Distribution::weighted(w, 5);
        yr::SampleOptions o; o.strata = 7;
        SampleStream<uint32_t> s(&k, SampleMode::SPREAD, 828u, o);
        const int n = 700000;
        long counts[5] = {};
        for (int i = 0; i < n; ++i) { const uint32_t v = s.next(); if (v < 5u) { ++counts[v]; } }
        CHECK(counts[2] == 0);
        CHECK(counts[0] + counts[1] + counts[3] + counts[4] == n);
        double expected[5];
        for (int i = 0; i < 5; ++i) { expected[i] = double(n) * w[i] / 4.0; }
        CHECK(chiSquare(counts, expected, 5) < chiCritical(3));
    }
    {
        const float x[3] = { 0.0f, 1.0f, 4.0f };
        const float dens[3] = { 0.0f, 2.0f, 0.5f };   // 넓이 1 + 3.75
        const Distribution d = Distribution::table(x, dens, 3);
        yr::SampleOptions o; o.strata = 64;
        SampleStream<float> s(&d, SampleMode::SPREAD, 99u, o);
        const int bins = 40, n = 400000;
        long counts[40] = {};
        for (int i = 0; i < n; ++i) {
            int b = int(double(s.next()) / 4.0 * bins);
            if (b >= bins) { b = bins - 1; }
            ++counts[b];
        }
        const auto cdf = [&](double v) {
            double area = 0.0;
            for (int i = 0; i < 2; ++i) {
                const double x0 = x[i], x1 = x[i + 1];
                if (v <= x0) { break; }
                const double e = v < x1 ? v : x1, t = e - x0, m = (double(dens[i + 1]) - dens[i]) / (x1 - x0);
                area += dens[i] * t + 0.5 * m * t * t;
            }
            return area / 4.75;
        };
        double expected[40];
        for (int i = 0; i < bins; ++i) { expected[i] = (cdf(4.0 * (i + 1) / bins) - cdf(4.0 * i / bins)) * n; }
        CHECK(chiSquare(counts, expected, bins) < chiCritical(bins - 1));
    }
    // 자연스러움 지표: 같은 무게 넷(번호마다 두 칸)에서 최대 연속 반복·다시 나오기까지 간격 분산이 INDEPENDENT 보다 작음
    {
        const float w4[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        const Distribution k = Distribution::weighted(w4, 4);
        const int n = 200000;
        SampleStream<uint32_t> ind(&k, SampleMode::INDEPENDENT, 1234u), spr(&k, SampleMode::SPREAD, 1234u);
        for (int i = 0; i < n; ++i) { g_runs[i] = ind.next(); }
        const int runInd = maxRun(g_runs, n);
        const double gapInd = gapVariance(g_runs, n, 0u);
        for (int i = 0; i < n; ++i) { g_runs[i] = spr.next(); }
        const int runSpr = maxRun(g_runs, n);
        const double gapSpr = gapVariance(g_runs, n, 0u);
        std::printf("spread metrics: max run %d → %d, gap variance %.2f → %.2f\n", runInd, runSpr, gapInd, gapSpr);
        CHECK(runSpr <= 4);              // 한 번호가 두 칸: 바퀴 끝 둘 + 다음 바퀴 첫 둘이 최대
        CHECK(runInd >= 7);              // 독립이면 20 만 개에 log4(n) 쯤
        CHECK(gapSpr < 0.5 * gapInd);    // 독립(기하 분포)은 p = 1/4 에서 분산 12
        // 연속: 8 개 창 평균의 분산이 독립의 절반 미만(칸 덕에 창마다 고루 퍼짐)
        const Distribution u = Distribution::uniform(0.0f, 1.0f);
        SampleStream<float> ui(&u, SampleMode::INDEPENDENT, 55u), us(&u, SampleMode::SPREAD, 55u);
        double vi = 0.0, vs = 0.0;
        const int windows = 20000;
        for (int wnd = 0; wnd < windows; ++wnd) {
            double a = 0.0, b = 0.0;
            for (int i = 0; i < 8; ++i) { a += ui.next(); b += us.next(); }
            a = a / 8.0 - 0.5; b = b / 8.0 - 0.5;
            vi += a * a; vs += b * b;
        }
        std::printf("spread window-mean variance %.6f → %.6f\n", vi / windows, vs / windows);
        CHECK(vs < 0.5 * vi);
    }
    // 건너뛰기: 위치를 n 으로 둔 Rng 로 만든 스트림 = 처음부터 n 개 꺼낸 스트림(바퀴 가운데·경계·K = 2·3·8·64)
    {
        const Distribution d = Distribution::normal(0.0f, 1.0f);
        const uint32_t ks[4] = { 2u, 3u, 8u, 64u };
        const uint64_t at[5] = { 0u, 1u, 7u, 8u, 1000003u };
        bool same = true;
        for (uint32_t k : ks) {
            yr::SampleOptions o; o.strata = k;
            for (uint64_t n : at) {
                SampleStream<float> walk(&d, SampleMode::SPREAD, 31u, o);
                for (uint64_t i = 0; i < n; ++i) { walk.next(); }
                Rng r(31u);
                r.seek(n);
                SampleStream<float> jump(&d, SampleMode::SPREAD, r, o);
                for (int i = 0; i < 200; ++i) { if (walk.next() != jump.next()) { same = false; } }
            }
        }
        CHECK(same);
        // 복사(되감기)는 칸 순서까지 그대로
        yr::SampleOptions o; o.strata = 5;
        SampleStream<float> s(&d, SampleMode::SPREAD, 8u, o);
        for (int i = 0; i < 13; ++i) { s.next(); }
        SampleStream<float> saved = s;
        float values[40];
        for (int i = 0; i < 40; ++i) { values[i] = s.next(); }
        same = true;
        for (int i = 0; i < 40; ++i) { if (saved.next() != values[i]) { same = false; } }
        CHECK(same);
        // 하위 스트림마다 다른 칸 순서
        const float w8[8] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        const Distribution k = Distribution::weighted(w8, 8);
        SampleStream<uint32_t> e1(&k, SampleMode::SPREAD, Rng(9u).split(1)), e2(&k, SampleMode::SPREAD, Rng(9u).split(2));
        bool differs = false;
        for (int i = 0; i < 64; ++i) { if (e1.next() != e2.next()) { differs = true; } }
        CHECK(differs);
    }
    CHECK(alerts() == before);
    // 잘못된 칸 수: 알림 뒤 늘 0
    before = alerts();
    {
        const Distribution u = Distribution::uniform(1.0f, 2.0f);
        yr::SampleOptions zero; zero.strata = 0;
        yr::SampleOptions over; over.strata = yr::SampleOptions::STRATA_MAX + 1u;
        yr::SampleOptions maxOk; maxOk.strata = yr::SampleOptions::STRATA_MAX;
        SampleStream<float> a(&u, SampleMode::SPREAD, 1u, zero), b(&u, SampleMode::SPREAD, 1u, over), c(&u, SampleMode::SPREAD, 1u, maxOk);
        CHECK(a.next() == 0.0f && b.next() == 0.0f && a.distribution() == nullptr);
        CHECK(c.distribution() == &u && c.next() >= 1.0f);
        // INDEPENDENT 는 칸 수를 보지 않음
        SampleStream<float> d(&u, SampleMode::INDEPENDENT, 1u, zero);
        CHECK(d.distribution() == &u && d.strata() == 1u);
        CHECK(alerts() - before == ALERTS_EXPECTED(2));
    }
}

// ---------------------------------------------------------------- SMOOTH(앞 값과 이어짐 — spec-39 축 1 ②)

/// 지연 lag 의 표본 자기상관.
static double autocorrelation(const float* v, int n, int lag) {
    double mean = 0.0;
    for (int i = 0; i < n; ++i) { mean += v[i]; }
    mean /= n;
    double num = 0.0, den = 0.0;
    for (int i = 0; i < n; ++i) {
        const double d = v[i] - mean;
        den += d * d;
        if (i + lag < n) { num += d * (v[i + lag] - mean); }
    }
    return num / den;
}

static float g_smooth[200000];

static void testSmooth() {
    long before = alerts();
    yr::SampleOptions defaults;
    CHECK(defaults.correlation == 0.9f);
    const int n = 200000;
    // 정규: 한 걸음 상관 ≈ ρ, 두 걸음 ≈ ρ², 평균·표준편차 유지, 잇단 차이의 평균 크기가 독립의 √(1−ρ) 쯤
    {
        const Distribution d = Distribution::normal(5.0f, 2.0f);
        SampleStream<float> s(&d, SampleMode::SMOOTH, 4711u);
        CHECK(s.mode() == SampleMode::SMOOTH && s.correlation() == 0.9f);
        for (int i = 0; i < n; ++i) { g_smooth[i] = s.next(); }
        CHECK(s.rng().position() == uint64_t(n));
        const double r1 = autocorrelation(g_smooth, n, 1), r2 = autocorrelation(g_smooth, n, 2), r10 = autocorrelation(g_smooth, n, 10);
        double sum = 0.0, sum2 = 0.0, step = 0.0;
        for (int i = 0; i < n; ++i) { sum += g_smooth[i]; sum2 += double(g_smooth[i]) * g_smooth[i]; if (i) { step += std::fabs(double(g_smooth[i]) - g_smooth[i - 1]); } }
        const double mean = sum / n, sd = std::sqrt(sum2 / n - mean * mean);
        SampleStream<float> ind(&d, SampleMode::INDEPENDENT, 4711u);
        double stepInd = 0.0;
        float last = ind.next();
        for (int i = 1; i < n; ++i) { const float v = ind.next(); stepInd += std::fabs(double(v) - last); last = v; }
        std::printf("smooth metrics: r1 %.4f r2 %.4f r10 %.4f, mean %.4f sd %.4f, mean |step| %.4f → %.4f\n", r1, r2, r10, mean, sd, stepInd / (n - 1), step / (n - 1));
        CHECK(std::fabs(r1 - 0.9) < 0.01);
        CHECK(std::fabs(r2 - 0.81) < 0.02);
        CHECK(std::fabs(r10 - 0.3487) < 0.04);   // ρ^10
        CHECK(std::fabs(mean - 5.0) < 0.1);       // 상관 때문에 유효 표본이 n/19 쯤
        CHECK(std::fabs(sd - 2.0) < 0.05);
        CHECK(step < 0.4 * stepInd);              // √(2(1−ρ)) = 0.447 의 기댓값 비, 여유를 둠
    }
    // 주변 분포 유지: 50 걸음마다 하나씩 솎아(ρ^50 ≈ 0.005, 거의 독립) 카이제곱 — 균등·표
    {
        const Distribution u = Distribution::uniform(-1.0f, 1.0f);
        SampleStream<float> s(&u, SampleMode::SMOOTH, 99u);
        const int bins = 32, m = 20000;
        long counts[32] = {};
        bool inRange = true;
        for (int i = 0; i < m; ++i) {
            for (int j = 0; j < 49; ++j) { s.next(); }
            const float v = s.next();
            if (!(v >= -1.0f && v < 1.0f)) { inRange = false; continue; }
            int b = int((double(v) + 1.0) * 0.5 * bins);
            if (b >= bins) { b = bins - 1; }
            ++counts[b];
        }
        CHECK(inRange);
        double expected[32];
        for (int i = 0; i < bins; ++i) { expected[i] = double(m) / bins; }
        CHECK(chiSquare(counts, expected, bins) < chiCritical(bins - 1));
        const float x[2] = { 0.0f, 1.0f };
        const float dens[2] = { 0.0f, 1.0f };   // F = x²
        const Distribution t = Distribution::table(x, dens, 2);
        yr::SampleOptions o; o.correlation = 0.5f;
        SampleStream<float> st(&t, SampleMode::SMOOTH, 7u, o);
        long tc[32] = {};
        for (int i = 0; i < m; ++i) {
            for (int j = 0; j < 9; ++j) { st.next(); }   // 0.5^10 ≈ 0.001
            int b = int(double(st.next()) * bins);
            if (b >= bins) { b = bins - 1; }
            ++tc[b];
        }
        double te[32];
        for (int i = 0; i < bins; ++i) { te[i] = (double(i + 1) * (i + 1) - double(i) * i) / (bins * bins) * m; }
        CHECK(chiSquare(tc, te, bins) < chiCritical(bins - 1));
    }
    // 첫 표본은 정상 분포에서(씨앗마다 첫 값 2 만 개 — 서로 독립): 정규 카이제곱
    {
        const Distribution d = Distribution::normal(0.0f, 1.0f);
        const int bins = 32, m = 20000;
        long counts[32] = {};
        for (int i = 0; i < m; ++i) {
            SampleStream<float> s(&d, SampleMode::SMOOTH, Rng(123u).split(uint64_t(i)));
            int b = int(normalCdf(s.next()) * bins);
            if (b >= bins) { b = bins - 1; }
            if (b < 0) { b = 0; }
            ++counts[b];
        }
        double expected[32];
        for (int i = 0; i < bins; ++i) { expected[i] = double(m) / bins; }
        CHECK(chiSquare(counts, expected, bins) < chiCritical(bins - 1));
    }
    // ρ = 0 이면 상관 없음, ρ = 0.99 면 더 매끄러움
    {
        const Distribution d = Distribution::normal(0.0f, 1.0f);
        yr::SampleOptions zero; zero.correlation = 0.0f;
        yr::SampleOptions high; high.correlation = 0.99f;
        SampleStream<float> a(&d, SampleMode::SMOOTH, 5u, zero), b(&d, SampleMode::SMOOTH, 5u, high);
        for (int i = 0; i < n; ++i) { g_smooth[i] = a.next(); }
        const double r0 = autocorrelation(g_smooth, n, 1);
        for (int i = 0; i < n; ++i) { g_smooth[i] = b.next(); }
        const double r99 = autocorrelation(g_smooth, n, 1);
        CHECK(std::fabs(r0) < 0.01);
        CHECK(std::fabs(r99 - 0.99) < 0.005);
    }
    // 결정성: 같은 씨앗 같은 열, 복사하면 z 까지 이어짐(되감기), 씨앗이 다르면 다름
    {
        const Distribution d = Distribution::uniform(0.0f, 10.0f);
        SampleStream<float> a(&d, SampleMode::SMOOTH, 1u), b(&d, SampleMode::SMOOTH, 1u), c(&d, SampleMode::SMOOTH, 2u);
        bool same = true, differs = false;
        for (int i = 0; i < 1000; ++i) { const float v = a.next(); if (v != b.next()) { same = false; } if (v != c.next()) { differs = true; } }
        CHECK(same && differs);
        SampleStream<float> saved = a;
        float values[100];
        for (int i = 0; i < 100; ++i) { values[i] = a.next(); }
        same = true;
        for (int i = 0; i < 100; ++i) { if (saved.next() != values[i]) { same = false; } }
        CHECK(same);
        // 위치를 옮긴 Rng 로 만들면 그 자리에서 새로 시작(z 없음): 첫 값은 ε(n) 하나로 정해짐 — 걸어온 열과는 다름
        Rng r(1u);
        r.seek(500u);
        SampleStream<float> fresh(&d, SampleMode::SMOOTH, r);
        SampleStream<float> walked(&d, SampleMode::SMOOTH, 1u);
        for (int i = 0; i < 500; ++i) { walked.next(); }
        CHECK(fresh.next() != walked.next());
        CHECK(fresh.rng().position() == 501u);
    }
    CHECK(alerts() == before);
    // 잘못된 상관·이산 분포: 알림 뒤 늘 0, 다른 모드는 상관을 보지 않음
    before = alerts();
    {
        const Distribution u = Distribution::uniform(1.0f, 2.0f);
        yr::SampleOptions one; one.correlation = 1.0f;
        yr::SampleOptions neg; neg.correlation = -0.1f;
        yr::SampleOptions nan; nan.correlation = std::nanf("");
        SampleStream<float> a(&u, SampleMode::SMOOTH, 1u, one), b(&u, SampleMode::SMOOTH, 1u, neg), c(&u, SampleMode::SMOOTH, 1u, nan);
        CHECK(a.next() == 0.0f && b.next() == 0.0f && c.next() == 0.0f && a.distribution() == nullptr);
        const float w[2] = { 1.0f, 1.0f };
        const Distribution k = Distribution::weighted(w, 2);
        SampleStream<uint32_t> discrete(&k, SampleMode::SMOOTH, 1u);
        CHECK(discrete.next() == 0u && discrete.next() == 0u && discrete.distribution() == nullptr);
        SampleStream<float> sp(&u, SampleMode::SPREAD, 1u, one), in(&u, SampleMode::INDEPENDENT, 1u, one);
        CHECK(sp.distribution() == &u && in.distribution() == &u && sp.correlation() == 0.0f);
        yr::SampleOptions almost; almost.correlation = 0.999f;
        SampleStream<float> ok(&u, SampleMode::SMOOTH, 1u, almost);
        CHECK(ok.distribution() == &u && ok.next() >= 1.0f);
        CHECK(alerts() - before == ALERTS_EXPECTED(4));
    }
}

// ---------------------------------------------------------------- 플랫폼 대조(이산 출력 비트 동일 — spec-39 축 5)

static void testPlatformHash() {
    // 가중 이산 4096 개 + Rng 원값·below·split 을 FNV-1a 64 로. 값이 바뀌면 열이 바뀐 것(어느 플랫폼에서든 같아야 함).
    const float w[5] = { 0.1f, 2.0f, 0.7f, 1.3f, 0.0f };
    const Distribution k = Distribution::weighted(w, 5);
    SampleStream<uint32_t> s(&k, SampleMode::INDEPENDENT, 0xC0FFEEu);
    uint64_t h = 0xCBF29CE484222325ull;
    for (int i = 0; i < 4096; ++i) { h = fnv64(h, s.next()); }
    Rng r(0xBADC0DEu);
    for (int i = 0; i < 256; ++i) { const uint64_t v = r.next(); h = fnv64(h, uint32_t(v)); h = fnv64(h, uint32_t(v >> 32)); }
    for (int i = 0; i < 256; ++i) { h = fnv64(h, r.below(1000u + uint32_t(i) * 7919u)); }
    for (uint64_t i = 0; i < 64; ++i) { h = fnv64(h, r.split(i).nextU32()); }
    yr::SampleOptions o7; o7.strata = 7;
    SampleStream<uint32_t> sp(&k, SampleMode::SPREAD, 0xFACADEu, o7), sp8(&k, SampleMode::SPREAD, 0xFACADEu);
    for (int i = 0; i < 4096; ++i) { h = fnv64(h, sp.next()); h = fnv64(h, sp8.next()); }
    std::printf("discrete hash %016llx\n", (unsigned long long)h);
    CHECK(h == 0xda06aa2f4a710e7full);   // win MSVC x64 에서 정함(X2, 2026-12-05) — android·웹도 같아야 함
}

int main() {
    testRng();
    testBelow();
    testUniform();
    testNormal();
    testWeighted();
    testTable();
    testInvalid();
    testStream();
    testSpread();
    testSmooth();
    testPlatformHash();
    std::printf("%s: %ld checks, %ld failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
