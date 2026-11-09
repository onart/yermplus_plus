// BigInt(spec-16 G) CPU 단위 시험·측정.
//   test_bigint          시험: 경계·고정 대조표(파이썬 int)·무작위 항등식·Karatsuba = 학교식·오류 상태·할당 없음(돌연변이도 이것)
//   test_bigint bench    ns/연산: 곱(학교식·Karatsuba 문턱별)·divmod·10진 쓰기/읽기, 자리 수별
// YR_BIGINT_TEST_HOOKS 로 빌드합니다(할당 실패 주입·문턱 바꾸기·Knuth 보정 횟수).
// 알림(YR_DEBUG_ALERT)은 디버그 빌드(NDEBUG 없음)에서 __debugbreak 이므로, 벡터 예외 처리기가 세고 다음 명령으로 넘깁니다.

#include "yr_bigint.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#if defined(_WIN32)
#   define NOMINMAX
#   include <Windows.h>
#endif

using yr::BigInt;
namespace hook = yr::detail;

#include "bigint_table.inc"

static long g_checks = 0;
static long g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static volatile long g_alerts = 0;
#if defined(_WIN32)
static LONG CALLBACK onBreak(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_BREAKPOINT) {
        ++g_alerts;
        e->ContextRecord->Rip += 1;   // int3 한 바이트를 건너뜀
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif
// 알림 수는 Windows 디버그 빌드에서만 셀 수 있습니다(그 밖은 알림이 없거나 프로그램이 죽음).
#if defined(_WIN32) && !defined(NDEBUG)
#   define ALERTS_COUNTED 1
#else
#   define ALERTS_COUNTED 0
#endif
#define CHECK_ALERTS(before, n) do { if (ALERTS_COUNTED) { CHECK(g_alerts - (before) == (n)); } } while (0)

static uint64_t g_rng = 0x9E3779B97F4A7C15ull;
static uint64_t rnd() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }

static const BigInt& two32() { static const BigInt v(uint64_t(1) << 32); return v; }

/// 위 자리부터 limbs[n-1..0] 로 값을 만듦(공개 연산만: x·2^32 + 자리).
static BigInt fromLimbs(const std::vector<uint32_t>& l, bool neg) {
    BigInt x;
    for (size_t i = l.size(); i-- > 0;) {
        x *= two32();
        x += BigInt(uint64_t(l[i]));
    }
    return neg ? -x : x;
}

/// 자리 n 개짜리 무작위(맨 위 자리 0 아님). 가끔 자리 전부 0xFFFFFFFF·0 섞기.
static BigInt randomBig(uint32_t n, bool neg) {
    std::vector<uint32_t> l(n);
    const uint64_t style = rnd() % 8;
    for (uint32_t i = 0; i < n; ++i) {
        const uint64_t r = rnd();
        l[i] = style == 0 ? 0xFFFFFFFFu : style == 1 ? ((r & 3) == 0 ? uint32_t(r >> 32) : 0u) : uint32_t(r >> 32);
    }
    if (n != 0 && l[n - 1] == 0) { l[n - 1] = 1; }
    return fromLimbs(l, neg);
}

static uint32_t randomSize() {
    const uint64_t r = rnd() % 100;
    if (r < 55) { return uint32_t(rnd() % 9); }
    if (r < 90) { return uint32_t(9 + rnd() % 200); }
    return uint32_t(200 + rnd() % 2800);
}

static bool isNeg(const BigInt& x) { return x < BigInt(); }

// ---------------------------------------------------------------- 경계
static void testEdges() {
    const BigInt zero, one(1), mone(-1);
    CHECK(zero.limbCount() == 0 && zero.toDecimal() == "0" && zero.low64() == 0 && zero.fitsInt64() && zero.toInt64() == 0);
    CHECK((-zero).toDecimal() == "0" && (one + mone) == zero && (one + mone).toDecimal() == "0");
    CHECK(BigInt::fromDecimal("-0") == zero && BigInt::fromDecimal("-0").toDecimal() == "0" && BigInt::fromDecimal("000123").toDecimal() == "123");
    const int64_t mn = std::numeric_limits<int64_t>::min(), mx = std::numeric_limits<int64_t>::max();
    const BigInt bmn(mn), bmx(mx), umx(std::numeric_limits<uint64_t>::max());
    CHECK(bmn.toDecimal() == "-9223372036854775808" && bmx.toDecimal() == "9223372036854775807" && umx.toDecimal() == "18446744073709551615");
    CHECK(bmn.fitsInt64() && bmx.fitsInt64() && !umx.fitsInt64() && bmn.toInt64() == mn && bmx.toInt64() == mx);
    CHECK(!(bmn - one).fitsInt64() && !(bmx + one).fitsInt64() && (bmx + one).toInt64() == mn && (bmn - one).toInt64() == mx);
    CHECK(bmn.low64() == (uint64_t(1) << 63) && umx.low64() == ~uint64_t(0) && umx.limbCount() == 2);
    CHECK((umx + one).toDecimal() == "18446744073709551616" && (umx + one).limbCount() == 3 && (umx + one).low64() == 0);
    CHECK((-umx - one).toDecimal() == "-18446744073709551616" && (-umx - one).toInt64() == 0);
    CHECK(BigInt(int64_t(-5)) / BigInt(2) == BigInt(-2) && BigInt(-5) % BigInt(2) == BigInt(-1) && BigInt(5) % BigInt(-2) == BigInt(1) && BigInt(5) / BigInt(-2) == BigInt(-2));
    CHECK(bmn / mone == bmx + one && bmn % mone == zero && bmn * mone == bmx + one);
    // 2^32·2^64 근처
    const BigInt p32(uint64_t(1) << 32), p64 = p32 * p32;
    CHECK(p64.toDecimal() == "18446744073709551616" && (p64 - one) == umx && (p32 - one).limbCount() == 1 && p32.limbCount() == 2);
    CHECK((p64 / p32) == p32 && (p64 % (p32 - one)) == one && divmod(p64 + p32, p32 + one).quot == p32 && divmod(p64 + p32, p32 + one).rem == zero);
    CHECK(BigInt::fromDecimal("4294967296") == p32 && BigInt::fromDecimal("4294967295") == p32 - one && BigInt::fromDecimal("-18446744073709551617") == -(p64 + one));
    // 올림·빌림이 끝까지 번짐: (2^(32k) − 1) + 1 = 2^(32k), 그 반대
    for (uint32_t k : { 1u, 2u, 3u, 7u, 64u, 300u }) {
        const BigInt p = yr::pow(BigInt(2), uint64_t(32) * k);
        const BigInt m = p - one;
        CHECK(m.limbCount() == k && p.limbCount() == k + 1);
        CHECK(m + one == p && p - one == m && -m - one == -p && one - p == -m);
        BigInt t = m;
        t += one;
        CHECK(t == p);
        t -= one;
        CHECK(t == m && m * m == p * p - p - p + one);
    }
    // 비교 6종(부호 넷, 같은 값)
    const BigInt a(7), b(-7), c(8);
    CHECK(b < a && a > b && a <= a && a >= a && a == a && !(a != a) && a != b && c > a && -c < b && !(a < a));
    CHECK(yr::abs(b) == a && yr::abs(a) == a && -b == a && yr::abs(zero) == zero);
    // double
    CHECK(zero.toDouble() == 0.0 && BigInt(-3).toDouble() == -3.0 && umx.toDouble() == 18446744073709551616.0 && bmn.toDouble() == -9223372036854775808.0);
    CHECK(BigInt(int64_t(9007199254740993)).toDouble() == 9007199254740992.0);   // 2^53+1 → 짝수 쪽
    CHECK(BigInt(int64_t(9007199254740995)).toDouble() == 9007199254740996.0);   // 2^53+3 → 짝수 쪽(위)
    CHECK(std::isinf(yr::pow(BigInt(2), 1024).toDouble()) && yr::pow(BigInt(2), 1023).toDouble() == std::ldexp(1.0, 1023));
    CHECK(std::isinf((yr::pow(BigInt(2), 1024) - yr::pow(BigInt(2), 970)).toDouble()));                 // DBL_MAX + 반 ulp → 짝수 쪽 = inf
    CHECK((yr::pow(BigInt(2), 1024) - yr::pow(BigInt(2), 970) - one).toDouble() == std::numeric_limits<double>::max());
    CHECK((-yr::pow(BigInt(2), 1100)).toDouble() == -std::numeric_limits<double>::infinity());
    // 반올림 자리가 딱 반일 때: 버린 아래 비트(sticky)가 있으면 위로, 없으면 짝수 쪽(아래).
    const BigInt p1023 = yr::pow(BigInt(2), 1023), p970 = yr::pow(BigInt(2), 970);
    CHECK((p1023 + p970).toDouble() == std::ldexp(1.0, 1023) && (p1023 + p970 + one).toDouble() == std::ldexp(1.0, 1023) + std::ldexp(1.0, 971));
    const BigInt p100 = yr::pow(BigInt(2), 100), p47 = yr::pow(BigInt(2), 47), p33 = yr::pow(BigInt(2), 33);
    CHECK((p100 + p47).toDouble() == std::ldexp(1.0, 100) && (p100 + p47 + p33).toDouble() == std::ldexp(1.0, 100) + std::ldexp(1.0, 48));
    CHECK((-zero) == zero && !isNeg(-zero) && (-(a - a)).toDecimal() == "0");
    // pow 경계
    CHECK(yr::pow(zero, 0) == one && yr::pow(zero, 3) == zero && yr::pow(mone, 7) == mone && yr::pow(mone, 8) == one && yr::pow(BigInt(5), 1) == BigInt(5));
}

// ---------------------------------------------------------------- 고정 대조표
static void testTables() {
    for (const auto& row : MUL_TABLE) {
        const BigInt a = BigInt::fromDecimal(row[0]), b = BigInt::fromDecimal(row[1]), p = BigInt::fromDecimal(row[2]);
        CHECK(a * b == p && b * a == p && (a * b).toDecimal() == row[2]);
        BigInt t = a;
        t *= b;
        CHECK(t == p);
    }
    for (const auto& row : DIV_TABLE) {
        const BigInt a = BigInt::fromDecimal(row[0]), b = BigInt::fromDecimal(row[1]), q = BigInt::fromDecimal(row[2]), r = BigInt::fromDecimal(row[3]);
        const yr::BigIntDivMod qr = divmod(a, b);
        CHECK(qr.quot == q && qr.rem == r && a / b == q && a % b == r);
        CHECK(qr.quot.toDecimal() == row[2] && qr.rem.toDecimal() == row[3]);
        BigInt t = a;
        t /= b;
        CHECK(t == q);
        t = a;
        t %= b;
        CHECK(t == r);
    }
    for (const auto& row : POW_TABLE) {
        CHECK(yr::pow(BigInt::fromDecimal(row.base), row.exp).toDecimal() == row.result);
    }
    for (const auto& row : DEC_TABLE) {
        const BigInt x = BigInt::fromDecimal(row.text);
        CHECK(!x.isError() && x.toDecimal() == row.text && x.low64() == row.low64 && isNeg(x) == row.neg);
        CHECK(x.toDouble() == std::strtod(row.text, nullptr));
    }
}

// ---------------------------------------------------------------- 무작위 항등식
static void testIdentities(int count) {
    const BigInt zero, one(1);
    for (int it = 0; it < count; ++it) {
        const BigInt a = randomBig(randomSize(), rnd() & 1);
        const BigInt b = randomBig(randomSize(), rnd() & 1);
        CHECK((a + b) - b == a && (a - b) + b == a && a + b == b + a && a - b == -(b - a));
        CHECK(a * b == b * a);
        CHECK(BigInt::fromDecimal(a.toDecimal()) == a);
        if (b != zero) {
            const yr::BigIntDivMod qr = divmod(a, b);
            CHECK(qr.quot * b + qr.rem == a);
            CHECK(yr::abs(qr.rem) < yr::abs(b));
            CHECK(qr.rem == zero || isNeg(qr.rem) == isNeg(a));
            CHECK(a / b == qr.quot && a % b == qr.rem);
        }
        if (it % 8 == 0) {
            const BigInt c = randomBig(randomSize() % 64, rnd() & 1);
            CHECK((a + b) * c == a * c + b * c);
            CHECK((a * b) * c == a * (b * c));
        }
        if (it % 16 == 0) {
            const double d = a.toDouble();
            const std::string s = a.toDecimal();
            CHECK(d == std::strtod(s.c_str(), nullptr) || (std::isinf(d) && std::isinf(std::strtod(s.c_str(), nullptr))));
        }
        // 별칭: 자기 자신과의 대입 꼴
        BigInt t = a;
        t += t;
        CHECK(t == a + a && t == a * BigInt(2));
        t = a;
        t -= t;
        CHECK(t == zero && !isNeg(t) && t.toDecimal() == "0");
        t = a;
        t *= t;
        CHECK(t == a * a && !isNeg(t));
        if (a != zero) {
            t = a;
            t /= t;
            CHECK(t == one);
            t = a;
            t %= t;
            CHECK(t == zero);
        }
        // 작은 값(64비트 안)과 섞기
        const BigInt s{ int64_t(rnd()) };
        CHECK((a + s) - s == a && (a * s) / (s == zero ? one : s) == (s == zero ? zero : a));
    }
}

// ---------------------------------------------------------------- Karatsuba = 학교식
static void testKaratsuba() {
    const uint32_t T = BigInt::KARATSUBA_LIMBS;
    const uint32_t sizes[][2] = { { T - 1, T - 1 }, { T, T }, { T + 1, T + 1 }, { T, T - 1 }, { T + 1, T }, { 2 * T, 2 * T }, { 2 * T + 1, 2 * T - 1 },
        { 3 * T + 1, 3 * T + 1 }, { 7 * T + 3, 7 * T + 3 }, { 10 * T, T }, { 10 * T + 5, T + 2 }, { 7 * T, 2 * T + 1 }, { 30 * T + 1, 3 * T },
        { 64, 64 }, { 100, 37 }, { 1000, 999 }, { 2000, 2000 } };
    for (int rep = 0; rep < 3; ++rep) {
        for (const auto& sz : sizes) {
            const BigInt a = randomBig(sz[0], rnd() & 1);
            const BigInt b = randomBig(sz[1], rnd() & 1);
            hook::bigintKaratsubaLimbs = 0xFFFFFFFFu;   // 학교식만
            const BigInt school = a * b;
            hook::bigintKaratsubaLimbs = 0;              // KARATSUBA_LIMBS
            const BigInt kara = a * b;
            hook::bigintKaratsubaLimbs = 4;              // 가장 깊은 재귀
            const BigInt deep = a * b;
            hook::bigintKaratsubaLimbs = 9;
            const BigInt odd = b * a;
            hook::bigintKaratsubaLimbs = 0;
            CHECK(kara == school && deep == school && odd == school);
        }
    }
}

// ---------------------------------------------------------------- Knuth D 보정 길
static void testKnuthPaths() {
    hook::bigintKnuthAdjust = 0;
    hook::bigintKnuthAddBack = 0;
    for (const auto& row : DIV_TABLE) {
        const yr::BigIntDivMod qr = divmod(BigInt::fromDecimal(row[0]), BigInt::fromDecimal(row[1]));
        CHECK(qr.quot.toDecimal() == row[2] && qr.rem.toDecimal() == row[3]);
    }
    std::printf("  Knuth D: 몫 추정 줄임 %llu, 되더하기 %llu\n", (unsigned long long)hook::bigintKnuthAdjust, (unsigned long long)hook::bigintKnuthAddBack);
    CHECK(hook::bigintKnuthAdjust > 0 && hook::bigintKnuthAddBack > 0);
}

// ---------------------------------------------------------------- 오류 상태
static void checkErrorValue(const BigInt& e) {
    const BigInt one(1);
    CHECK(e.isError() && e.limbCount() == 0 && e.low64() == 0 && e.toInt64() == 0 && !e.fitsInt64() && std::isnan(e.toDouble()) && e.toDecimal() == "nan");
    CHECK(!(e == e) && !(e != e) && !(e < one) && !(e <= one) && !(e > one) && !(e >= one) && !(one == e) && !(one != e) && !(one < e));
}

static void testErrors() {
    const BigInt big = randomBig(50, false), big2 = randomBig(40, true), one(1);
    // 할당 실패 주입: 다음 할당 하나가 실패하게 하고 연산 하나 → 오류·알림 한 번.
    struct Op { const char* name; BigInt (*run)(const BigInt&, const BigInt&); };
    const Op ops[] = {
        { "copy", [](const BigInt& a, const BigInt&) { return BigInt(a); } },
        { "+", [](const BigInt& a, const BigInt& b) { return a + a + b * BigInt(0); } },
        { "-", [](const BigInt& a, const BigInt& b) { return a - b; } },
        { "*", [](const BigInt& a, const BigInt& b) { return a * b; } },
        { "/", [](const BigInt& a, const BigInt& b) { return (a * a) / b; } },
        { "%", [](const BigInt& a, const BigInt& b) { return (a * a) % b; } },
        { "pow", [](const BigInt& a, const BigInt&) { return yr::pow(a, 5); } },
        { "fromDecimal", [](const BigInt& a, const BigInt&) { static const std::string s = a.toDecimal(); return BigInt::fromDecimal(s); } },
        { "+=", [](const BigInt& a, const BigInt& b) { BigInt t(int64_t(3)); t += a; t += b; return t; } },
        { "*=", [](const BigInt& a, const BigInt& b) { BigInt t(int64_t(3)); t *= a; t *= b; return t; } },
    };
    for (const Op& op : ops) {
        // 정상 실행의 할당 수를 세고, 그 안의 각 번째를 하나씩 실패시킴.
        op.run(big, big2);   // 안의 static(10진 문자열) 먼저 만듦
        const uint64_t c0 = hook::bigintAllocCount;
        const BigInt good = op.run(big, big2);
        const uint64_t allocs = hook::bigintAllocCount - c0;
        CHECK(!good.isError() && allocs > 0);
        for (uint64_t k = 1; k <= allocs; ++k) {
            const long al = g_alerts;
            hook::bigintAllocFailAt = hook::bigintAllocCount + k;
            const BigInt e = op.run(big, big2);
            hook::bigintAllocFailAt = 0;
            if (!e.isError()) { std::printf("  %s: %llu 번째 할당 실패가 오류가 되지 않음\n", op.name, (unsigned long long)k); }
            CHECK(e.isError());
            CHECK_ALERTS(al, 1);
            checkErrorValue(e);
        }
    }
    // toDecimal 할당 실패 → "nan"·알림 한 번
    {
        const long al = g_alerts;
        hook::bigintAllocFailAt = hook::bigintAllocCount + 1;
        const std::string s = big.toDecimal();
        hook::bigintAllocFailAt = 0;
        CHECK(s == "nan");
        CHECK_ALERTS(al, 1);
    }
    // 퍼짐: 오류 값으로 하는 연산은 알림 없이 오류
    hook::bigintAllocFailAt = hook::bigintAllocCount + 1;
    const BigInt e(big);
    hook::bigintAllocFailAt = 0;
    const long al = g_alerts;
    checkErrorValue(e);
    checkErrorValue(e + one);
    checkErrorValue(one - e);
    checkErrorValue(e * big);
    checkErrorValue(big / e);
    checkErrorValue(e % one);
    checkErrorValue(-e);
    checkErrorValue(yr::abs(e));
    checkErrorValue(yr::pow(e, 3));
    checkErrorValue(yr::pow(e, 0));
    checkErrorValue(divmod(e, big).quot);
    checkErrorValue(divmod(big, e).rem);
    checkErrorValue(BigInt(e));
    BigInt t = big;
    t = e;
    checkErrorValue(t);
    t = big;
    t += e;
    checkErrorValue(t);
    t *= one;
    checkErrorValue(t);
    t = big;
    t %= e;
    checkErrorValue(t);
    BigInt m(std::move(t));
    checkErrorValue(m);
    CHECK_ALERTS(al, 0);
    // 오류에서 다시 값으로: 대입하면 돌아옴
    m = big;
    CHECK(!m.isError() && m == big);
    // 0 으로 나누기 → 오류·알림 한 번(몫·나머지 둘 다 오류지만 알림은 하나)
    {
        const long a0 = g_alerts;
        const yr::BigIntDivMod qr = divmod(big, BigInt());
        CHECK_ALERTS(a0, 1);
        checkErrorValue(qr.quot);
        checkErrorValue(qr.rem);
        const long a1 = g_alerts;
        checkErrorValue(one / BigInt());
        checkErrorValue(one % BigInt());
        CHECK_ALERTS(a1, 2);
    }
    // 잘못된 10진 문자열
    for (const char* s : { "", "-", "+1", " 1", "1 ", "12a", "--1", "1-", "0x10", "1.5", "-a" }) {
        const long a0 = g_alerts;
        const BigInt x = BigInt::fromDecimal(s);
        CHECK_ALERTS(a0, 1);
        checkErrorValue(x);
    }
}

// ---------------------------------------------------------------- 64비트 안 값은 할당 없음
static void testNoAlloc() {
    const uint64_t c0 = hook::bigintAllocCount;
    BigInt a(int64_t(-123456789012345)), b(uint64_t(0xFFFFFFFFull)), c(int64_t(1) << 40);
    BigInt s = a + c;
    s -= b;
    s = b * b;                                   // 32×32 → 64
    s = c + c;                                   // 2 자리 + 2 자리, 올림 없음
    s = (c * BigInt(1000)) / BigInt(7);
    s %= BigInt(int64_t(-99991));
    s = BigInt::fromDecimal("18446744073709551615");   // 20 자리, 64비트 안
    s = BigInt::fromDecimal("-9223372036854775808");
    s = (c * BigInt(1000)) / (c + BigInt(3));          // 2 자리 / 2 자리
    s = BigInt(uint64_t(0xFFFFFFFFFFull)) * BigInt(int64_t(-0x7FFFFF));   // 2 자리 × 1 자리, 64비트 안
    const std::string txt = s.toDecimal();             // std::string 밖 할당 없음
    (void)txt;
    s = yr::pow(BigInt(3), 40);
    BigInt cp(s);
    cp = a;
    BigInt mv(std::move(cp));
    (void)mv;
    if (hook::bigintAllocCount != c0) { std::printf("  noalloc: %llu 번 할당\n",(unsigned long long)(hook::bigintAllocCount - c0)); }
    CHECK(hook::bigintAllocCount == c0);
    // 용량은 줄지 않음: 큰 값 뒤 작은 값을 대입해도 다시 할당하지 않음
    BigInt big = randomBig(100, false);
    const BigInt r60 = randomBig(60, false);
    const BigInt five(5), mone(-1);
    const uint64_t c1 = hook::bigintAllocCount;
    big = five;                                  // 복사 대입은 용량 재사용(이동 대입은 포인터를 바꿈)
    big += r60;
    big = r60;
    big = mone;
    CHECK(hook::bigintAllocCount == c1 && big == BigInt(-1) && big.low64() == 1 && big.limbCount() == 1);
}

// ---------------------------------------------------------------- 측정
template<class F> static double bestNs(F&& f, int reps) {
    double best = 1e300;
    for (int k = 0; k < 5; ++k) {
        const auto t0 = std::chrono::steady_clock::now();
        for (int r = 0; r < reps; ++r) { f(); }
        const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / reps;
        if (ns < best) { best = ns; }
    }
    return best;
}
static volatile uint64_t g_sink = 0;

static void bench() {
    std::printf("bench: ns/연산, 5번 중 최소. 자리 = 32비트. KARATSUBA_LIMBS = %u\n", BigInt::KARATSUBA_LIMBS);
    std::printf("곱(같은 길이): 학교식 대 Karatsuba 문턱 T\n");
    const uint32_t ts[] = { 16, 24, 32, 40, 48, 64, 96 };
    std::printf("  %5s | %10s", "자리", "학교식");
    for (uint32_t t : ts) { std::printf(" | T=%-7u", t); }
    std::printf("\n");
    for (uint32_t n : { 8u, 16u, 24u, 32u, 40u, 48u, 64u, 80u, 96u, 128u, 192u, 256u, 512u, 1024u, 2048u, 4096u }) {
        const BigInt a = randomBig(n, false), b = randomBig(n, false);
        const int reps = int(2000000 / (uint64_t(n) * n) + 3);
        hook::bigintKaratsubaLimbs = 0xFFFFFFFFu;
        const double school = bestNs([&] { g_sink += (a * b).low64(); }, reps);
        std::printf("  %5u | %10.0f", n, school);
        for (uint32_t t : ts) {
            hook::bigintKaratsubaLimbs = t;
            std::printf(" | %9.0f", bestNs([&] { g_sink += (a * b).low64(); }, reps));
        }
        hook::bigintKaratsubaLimbs = 0;
        std::printf("\n");
        std::fflush(stdout);
    }
    std::printf("나머지(KARATSUBA_LIMBS): 곱 n×n · 한쪽만 긴 곱 8n×n · divmod(2n 자리 / n 자리) · divmod(n / 1 자리) · 10진 쓰기 · 읽기\n");
    for (uint32_t n : { 2u, 4u, 8u, 16u, 32u, 64u, 128u, 256u, 512u, 1024u, 2048u, 4096u }) {
        const BigInt a = randomBig(n, false), b = randomBig(n, false), a2 = randomBig(2 * n, false), a8 = randomBig(8 * n, false), d1(uint64_t(4000000007u));
        const int reps = int(1000000 / (uint64_t(n) * n) + 3);
        const double m = bestNs([&] { g_sink += (a * b).low64(); }, reps);
        const double mu = bestNs([&] { g_sink += (a8 * b).low64(); }, reps / 8 + 1);
        const double dv = bestNs([&] { g_sink += divmod(a2, b).rem.low64(); }, reps);
        const double d1t = bestNs([&] { g_sink += (a / d1).low64(); }, reps * 4);
        const std::string s = a.toDecimal();
        const double ws = bestNs([&] { g_sink += a.toDecimal().size(); }, reps / 4 + 1);
        const double rs = bestNs([&] { g_sink += BigInt::fromDecimal(s).low64(); }, reps / 4 + 1);
        std::printf("  %5u 자리 | 곱 %11.0f | 8n×n %11.0f | divmod %11.0f | /1자리 %9.0f | 10진 쓰기 %11.0f | 읽기 %11.0f\n", n, m, mu, dv, d1t, ws, rs);
        std::fflush(stdout);
    }
    std::printf("작은 값(64비트 안): + %.2f · × %.2f · / %.2f ns\n",
        bestNs([&] { BigInt x(int64_t(g_sink | 1)); g_sink += (x + BigInt(12345)).low64(); }, 2000000),
        bestNs([&] { BigInt x(int64_t(g_sink & 0xFFFFFFFF)); g_sink += (x * BigInt(12345)).low64(); }, 2000000),
        bestNs([&] { BigInt x(int64_t(g_sink | 1)); g_sink += (x / BigInt(12345)).low64(); }, 2000000));
}

int main(int argc, char** argv) {
#if defined(_WIN32)
    AddVectoredExceptionHandler(1, onBreak);
#endif
    const char* mode = argc > 1 ? argv[1] : "";
    if (std::strcmp(mode, "bench") == 0) { bench(); return 0; }
    const int count = std::getenv("YR_BIGINT_COUNT") ? std::atoi(std::getenv("YR_BIGINT_COUNT")) : 300;
    const auto t0 = std::chrono::steady_clock::now();
    testEdges();
    testTables();
    testKnuthPaths();
    testKaratsuba();
    testErrors();
    testNoAlloc();
    testIdentities(count);
    std::printf("%s: %ld checks, %ld failed, alerts %ld (%s), %.1fs\n", g_failed ? "FAIL" : "OK", g_checks, g_failed, long(g_alerts),
        ALERTS_COUNTED ? "셈" : "안 셈", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    return g_failed ? 1 : 0;
}
