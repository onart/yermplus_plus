// ConstDivisor(spec-15 B) CPU 단위 시험·측정.
//   test_const_divisor           빠른 시험: 극값·경계·64비트 무작위·4칸 대조, 32비트는 줄인 표본(돌연변이도 이것)
//   test_const_divisor full      u32·i32 제수 몇 개로 피제수 2^32 전수(스칼라 div·mod·divmod 와 4칸), 스레드 병렬
//   test_const_divisor bench     ns/연산: 하드웨어 / · 컴파일 타임 상수 / · ConstDivisor, 처리량 꼴과 종속 사슬 꼴, div4 지금 판 대비
// 알림(YR_DEBUG_ALERT)은 디버그 빌드(NDEBUG 없음)에서 __debugbreak 이므로, 벡터 예외 처리기가 세고 다음 명령으로 넘깁니다.
// YR_SIMD_SCALAR_TEST 를 정의하면 4칸을 intrinsic 없는 판(yr_simd_ops_scalar.h)으로 시험합니다.

#if defined(YR_SIMD_SCALAR_TEST)
#   include "../core/yr_hardware.h"
#   include <cstdint>
namespace yr { enum class Swizzle : uint8_t { X = 0, Y = 1, Z = 2, W = 3 }; }
#   include "yr_simd_ops_scalar.h"
#   define YR_TEST_SIMD_NAME "scalar"
#else
#   include "yr_simd_ops.h"
#   if defined(YR_SIMD_SSE2)
#       define YR_TEST_SIMD_NAME "sse2"
#   elif defined(YR_SIMD_NEON)
#       define YR_TEST_SIMD_NAME "neon"
#   else
#       define YR_TEST_SIMD_NAME "scalar"
#   endif
#endif
#include "yr_const_divisor.h"
#if !defined(YR_SIMD_SCALAR_TEST)
#   include "yr_math.h"
#endif

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <thread>
#include <type_traits>
#include <vector>

#if defined(_WIN32)
#   define NOMINMAX
#   include <Windows.h>
#endif

using yr::ConstDivisor;

static std::atomic<long> g_checks{ 0 };
static std::atomic<long> g_failed{ 0 };
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

[[maybe_unused]] static volatile long g_alerts = 0;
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

// ---------------------------------------------------------------- 기준: C++ / · % 에 두 예외(0 제수, 최소 / −1)
template<class T> static T refDiv(T n, T d) {
    if (d == 0) { return T(0); }
    if constexpr (std::is_signed_v<T>) { if (d == T(-1)) { return T(std::make_unsigned_t<T>(0) - std::make_unsigned_t<T>(n)); } }
    return T(n / d);
}
template<class T> static T refMod(T n, T d) {
    if (d == 0) { return n; }
    if constexpr (std::is_signed_v<T>) { if (d == T(-1)) { return T(0); } }
    return T(n % d);
}

static uint64_t g_rng = 0x9E3779B97F4A7C15ull;
static uint64_t rnd() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }

/// n 하나를 div·mod·divmod 로 대조. 틀리면 값을 찍고 false.
template<class T> static bool one(const ConstDivisor<T>& cd, T n) {
    const T d = cd.divisor();
    const T q = cd.div(n), r = cd.mod(n);
    const yr::DivMod<T> qr = cd.divmod(n);
    const T eq = refDiv(n, d), er = refMod(n, d);
    if (q == eq && r == er && qr.quot == eq && qr.rem == er) { return true; }
    std::printf("  T%zu%s d %lld n %lld: div %lld mod %lld divmod %lld %lld, want %lld %lld (path %d m %llu s %u limit %llu)\n",
        sizeof(T) * 8, std::is_signed_v<T> ? "s" : "u", (long long)d, (long long)n, (long long)q, (long long)r, (long long)qr.quot, (long long)qr.rem,
        (long long)eq, (long long)er, int(cd.path()), (unsigned long long)cd.magic(), cd.shift(), (unsigned long long)cd.limit());
    return false;
}

/// 제수 하나: 극값·d 의 배수 앞뒤·limit 앞뒤·무작위.
template<class T> static void edgeAndRandom(T d, int randomCount) {
    using U = std::make_unsigned_t<T>;
    const ConstDivisor<T> cd(d);
    const T lo = std::numeric_limits<T>::min(), hi = std::numeric_limits<T>::max();
    auto wrap = [](T a, int64_t b) { return T(U(a) + U(b)); };   // 감싸기 더하기(부호 있는 넘침 UB 를 피함)
    std::vector<T> ns = { T(0), T(1), T(2), T(3), lo, hi, T(lo + 1), T(hi - 1), T(hi / 2), T(hi / 2 + 1), d, wrap(d, 1), wrap(d, -1) };
    if constexpr (std::is_signed_v<T>) {
        for (T v : { T(-1), T(-2), T(-3), T(lo / 2), T(lo / 2 - 1), wrap(T(U(0) - U(d)), 0), wrap(T(U(0) - U(d)), 1), wrap(T(U(0) - U(d)), -1) }) { ns.push_back(v); }
    }
    // |d|·k 앞뒤(k 는 작은 수와 최대 근처).
    const U ad = cd.absDivisor();
    if (ad > 1) {
        const U maxMag = std::is_signed_v<T> ? (U(1) << (sizeof(T) * 8 - 1)) - 1 : U(~U(0));
        const U kTop = maxMag / ad;
        for (U k : { U(1), U(2), U(3), U(kTop / 2), U(kTop - 1), kTop }) {
            if (k == 0) { continue; }
            const U base = k * ad;
            for (U off : { U(0), U(1), U(-1) }) {
                const U v = U(base + off);
                if (v > maxMag) { continue; }
                ns.push_back(T(v));
                if constexpr (std::is_signed_v<T>) { ns.push_back(T(U(0) - v)); }
            }
        }
    }
    // limit 앞뒤(빠른 길·하드웨어 길 경계).
    if (cd.path() == ConstDivisor<T>::Path::MAGIC) {
        for (U off : { U(0), U(1), U(2), U(-1), U(-2) }) {
            const U v = U(cd.limit() + off);
            ns.push_back(T(v));
            if constexpr (std::is_signed_v<T>) { ns.push_back(T(U(0) - v)); }
        }
    }
    for (int i = 0; i < randomCount; ++i) {
        const uint64_t r = rnd();
        ns.push_back(T(r >> (r & 63)));   // 여러 크기
        ns.push_back(T(r));
    }
    for (T n : ns) { CHECK(one(cd, n)); }
}

// ---------------------------------------------------------------- 만들기
static void testBuild() {
    using P32 = ConstDivisor<uint32_t>::Path;
    CHECK(ConstDivisor<uint32_t>().path() == P32::UNIT && ConstDivisor<uint32_t>().divisor() == 1);
    CHECK(ConstDivisor<uint32_t>(1).path() == P32::UNIT);
    CHECK(ConstDivisor<uint32_t>(16).path() == P32::POW2 && ConstDivisor<uint32_t>(16).shift() == 4);
    CHECK(ConstDivisor<uint32_t>(0x80000000u).path() == P32::POW2 && ConstDivisor<uint32_t>(0x80000000u).shift() == 31);
    CHECK(ConstDivisor<uint32_t>(7).path() == P32::MAGIC && ConstDivisor<uint32_t>(7).checked());
    CHECK(!ConstDivisor<uint32_t>(3).checked() && !ConstDivisor<uint32_t>(10).checked() && !ConstDivisor<uint32_t>(0xFFFFFFFFu).checked());
    CHECK(ConstDivisor<uint32_t>(7).magic() > 0xFFFFFFFFull);      // 33비트 m
    CHECK(ConstDivisor<uint32_t>(7).limit() < 0xFFFFFFFFu && ConstDivisor<uint32_t>(7).limit() > 0xC0000000u);
    using P = ConstDivisor<int32_t>::Path;
    CHECK(ConstDivisor<int32_t>(-1).path() == P::UNIT && ConstDivisor<int32_t>(-1).divisorSign() == 0xFFFFFFFFu);
    CHECK(ConstDivisor<int32_t>(INT32_MIN).path() == P::POW2 && ConstDivisor<int32_t>(INT32_MIN).absDivisor() == 0x80000000u);
    CHECK(ConstDivisor<int32_t>(-8).path() == P::POW2 && ConstDivisor<int32_t>(-8).shift() == 3);
    CHECK(ConstDivisor<int64_t>(INT64_MIN).path() == ConstDivisor<int64_t>::Path::POW2 && ConstDivisor<int64_t>(INT64_MIN).shift() == 63);
    CHECK(ConstDivisor<uint64_t>(7).checked() && ConstDivisor<uint64_t>(7).limit() >= 0x80000000ull);   // 64비트: 대략 2^32(d=7 은 약 3.76e9)
    CHECK(ConstDivisor<int64_t>(-7).checked() && ConstDivisor<int64_t>(-7).limit() >= 0x80000000ull);
    std::printf("  limit: u64 d=7 %llu, u64 d=1e9+7 %llu, i64 d=-7 %llu\n", (unsigned long long)ConstDivisor<uint64_t>(7).limit(), (unsigned long long)ConstDivisor<uint64_t>(1000000007).limit(), (unsigned long long)ConstDivisor<int64_t>(-7).limit());
#ifndef NDEBUG
    { const long b = g_alerts; const ConstDivisor<uint32_t> z(0); CHECK(g_alerts - b == 1 && z.path() == P32::ZERO); }
    { const long b = g_alerts; const ConstDivisor<int64_t> z(0); CHECK(g_alerts - b == 1 && z.path() == ConstDivisor<int64_t>::Path::ZERO); }
    { const long b = g_alerts; const ConstDivisor<uint32_t> z(0); (void)z.div(5); (void)z.mod(5); (void)z.divmod(5); CHECK(g_alerts - b == 1); }   // 나눌 때는 알림 없음
#endif
    // i32: 모든 |d| 가 늘 빠른 경로(checked == false)인지 — 3..2^20 전부와 큰 무작위.
    long i32Checked = 0, u32Checked = 0, u32Total = 0;
    for (int32_t d = 3; d < (1 << 20); ++d) {
        if ((d & (d - 1)) == 0) { continue; }
        if (ConstDivisor<int32_t>(d).checked() || ConstDivisor<int32_t>(-d).checked()) { ++i32Checked; }
        if (ConstDivisor<int32_t>(d).limit() != 0x80000000u) { ++i32Checked; }    // 늘 빠른 경로면 limit 은 |INT_MIN|
        ++u32Total;
        const ConstDivisor<uint32_t> ud{ uint32_t(d) };
        if (ud.checked()) { ++u32Checked; }
        else if (ud.limit() != 0xFFFFFFFFu) { ++i32Checked; }                     // 늘 빠른 경로면 limit 은 UINT_MAX
    }
    for (int i = 0; i < 200000; ++i) {
        const int32_t d = int32_t(rnd());
        if (d == 0 || d == INT32_MIN || ((d < 0 ? -d : d) & ((d < 0 ? -d : d) - 1)) == 0) { continue; }
        if (ConstDivisor<int32_t>(d).checked()) { ++i32Checked; }
    }
    CHECK(i32Checked == 0);
    std::printf("  u32 checked: %ld / %ld (d < 2^20, 2의 거듭제곱 뺌)\n", u32Checked, u32Total);
}

// ---------------------------------------------------------------- 극값·경계·무작위(타입 넷)
template<class T> static std::vector<T> divisorList() {
    std::vector<T> ds = { T(0), T(1), T(2), T(3), T(5), T(6), T(7), T(10), T(11), T(13), T(25), T(100), T(641), T(1000), T(1000003),
        T(65535), T(65536), T(65537), std::numeric_limits<T>::max(), T(std::numeric_limits<T>::max() - 1), T(std::numeric_limits<T>::max() / 2),
        T(std::numeric_limits<T>::max() / 3), T(std::numeric_limits<T>::max() / 7) };
    for (unsigned k = 1; k < sizeof(T) * 8 - (std::is_signed_v<T> ? 1 : 0); k += 5) { ds.push_back(T(T(1) << k)); ds.push_back(T((T(1) << k) + 1)); ds.push_back(T((T(1) << k) - 1)); }
    if constexpr (sizeof(T) == 8) { for (uint64_t v : { 0xFFFFFFFFull, 0x100000001ull, 0xFFFFFFFBull, 1000000007ull * 3, 0x7FFFFFFFFFFFFFE7ull }) { ds.push_back(T(v)); } }
    else { ds.push_back(T(0x80000001u)); ds.push_back(T(0xFFFFFFFBu)); ds.push_back(T(1000000007u)); }
    if constexpr (std::is_signed_v<T>) {
        const size_t n = ds.size();
        for (size_t i = 0; i < n; ++i) { if (ds[i] > 0) { ds.push_back(T(-ds[i])); } }
        ds.push_back(std::numeric_limits<T>::min());
        ds.push_back(T(std::numeric_limits<T>::min() + 1));
    }
    else { ds.push_back(T(T(1) << (sizeof(T) * 8 - 1))); ds.push_back(T((T(1) << (sizeof(T) * 8 - 1)) + 1)); }
    return ds;
}

template<class T> static void testType(int randomCount) {
#ifndef NDEBUG
    const long before = g_alerts;
#endif
    long zeroCount = 0;
    for (T d : divisorList<T>()) { edgeAndRandom(d, randomCount); zeroCount += d == 0 ? 1 : 0; }
    // 무작위 제수(여러 비트 폭).
    for (int i = 0; i < 300; ++i) {
        const uint64_t r = rnd();
        T d = T(r >> (r & 63));
        if (d == 0) { d = 3; }
        edgeAndRandom(d, randomCount / 4);
    }
#ifndef NDEBUG
    CHECK(g_alerts - before == zeroCount);
#endif
}

// ---------------------------------------------------------------- 4칸: 스칼라와 칸별 같음
template<class T> static bool lanes(const ConstDivisor<T>& cd, const T* a) {
    alignas(16) T in[4], q[4], r[4], q2[4];
    std::memcpy(in, a, sizeof(in));
    yr::simd::div4(q, in, cd);
    yr::simd::mod4(r, in, cd);
    std::memcpy(q2, in, sizeof(in));
    yr::simd::div4(q2, q2, cd);    // 제자리
    for (int i = 0; i < 4; ++i) {
        if (q[i] != cd.div(a[i]) || r[i] != cd.mod(a[i]) || q2[i] != q[i]) {
            std::printf("  4칸 T%zu%s d %lld lane %d a %lld: div4 %lld mod4 %lld, scalar %lld %lld\n", sizeof(T) * 8, std::is_signed_v<T> ? "s" : "u",
                (long long)cd.divisor(), i, (long long)a[i], (long long)q[i], (long long)r[i], (long long)cd.div(a[i]), (long long)cd.mod(a[i]));
            return false;
        }
    }
    return true;
}

template<class T> static void testSimd() {
#ifndef NDEBUG
    const long before = g_alerts;
#endif
    long zeroCount = 0;
    for (T d : divisorList<T>()) {
        zeroCount += d == 0 ? 1 : 0;
        const ConstDivisor<T> cd(d);
        const T lo = std::numeric_limits<T>::min(), hi = std::numeric_limits<T>::max();
        using U = std::make_unsigned_t<T>;
        auto wrap = [](T a, int64_t b) { return T(U(a) + U(b)); };
        const T lim = T(cd.limit());
        const T nlim = T(U(0) - U(lim));
        const T vs[][4] = {
            { T(0), T(1), T(2), T(3) }, { lo, hi, T(lo + 1), T(hi - 1) }, { d, wrap(d, 1), wrap(d, -1), T(U(0) - U(d)) },
            { lim, wrap(lim, 1), wrap(lim, -1), T(0) }, { wrap(lim, 1), T(5), T(6), T(7) },   // 한 칸만 limit 을 넘음
            { nlim, wrap(nlim, -1), T(1), T(-1) },
        };
        for (const auto& v : vs) { CHECK(lanes(cd, v)); }
        for (int i = 0; i < 400; ++i) {
            T v[4];
            for (T& x : v) { const uint64_t r = rnd(); x = T(r >> (r & 31)); }
            CHECK(lanes(cd, v));
        }
#if !defined(YR_SIMD_SCALAR_TEST)
        // IntVec4 연산자는 div4·mod4 로 넘김.
        yr::detail::IntVec4<T> v(T(100), T(-7), hi, lo), w = v;
        const yr::detail::IntVec4<T> q = v / cd, r = v % cd;
        w /= cd;
        bool ok = w == q;
        w = v;
        w %= cd;
        ok = ok && w == r;
        for (int i = 0; i < 4; ++i) { ok = ok && q[i] == cd.div(v[i]) && r[i] == cd.mod(v[i]); }
        CHECK(ok);
#endif
    }
#ifndef NDEBUG
    CHECK(g_alerts - before == zeroCount);
#endif
}

// ---------------------------------------------------------------- 32비트 전수(또는 표본): 스칼라 대조 + 4칸 대조
template<class T> static long sweep(T d, uint64_t step, unsigned threads) {
    const ConstDivisor<T> cd(d);
    std::atomic<long> bad{ 0 };
    std::vector<std::thread> ts;
    const uint64_t total = uint64_t(1) << 32;
    for (unsigned t = 0; t < threads; ++t) {
        ts.emplace_back([&, t] {
            const uint64_t begin = total / threads * t, end = t + 1 == threads ? total : total / threads * (t + 1);
            long localBad = 0;
            alignas(16) T in[4], q[4], r[4];
            int k = 0;
            for (uint64_t i = begin; i < end; i += step) {
                const T n = T(uint32_t(i));
                const T eq = refDiv(n, d), er = refMod(n, d);
                const yr::DivMod<T> qr = cd.divmod(n);
                if (cd.div(n) != eq || cd.mod(n) != er || qr.quot != eq || qr.rem != er) {
                    if (localBad++ < 3) { one(cd, n); }
                }
                in[k++] = n;
                if (k == 4) {
                    k = 0;
                    yr::simd::div4(q, in, cd);
                    yr::simd::mod4(r, in, cd);
                    for (int j = 0; j < 4; ++j) {
                        if (q[j] != refDiv(in[j], d) || r[j] != refMod(in[j], d)) {
                            if (localBad++ < 3) { std::printf("  4칸 d %lld n %lld: %lld %lld\n", (long long)d, (long long)in[j], (long long)q[j], (long long)r[j]); }
                        }
                    }
                }
            }
            bad += localBad;
        });
    }
    for (auto& t : ts) { t.join(); }
    return bad;
}

template<class T> static std::vector<T> sweepDivisors() {
    if constexpr (std::is_signed_v<T>) { return { T(0), T(1), T(-1), T(2), T(-2), T(3), T(-3), T(7), T(-7), T(10), T(641), T(-1000003), T(1 << 16), T(INT32_MIN), T(INT32_MAX), T(INT32_MIN + 1), T(0x40000001), T(-0x2AAAAAAB) }; }
    else { return { T(0), T(1), T(2), T(3), T(7), T(10), T(641), T(1000003), T(1u << 16), T(0x80000000u), T(0x80000001u), T(0xFFFFFFFFu), T(0xFFFFFFFEu), T(0x55555555u), T(19), T(0x3FFFFFFFu) }; }
}

static void testSweep(bool full) {
    // YR_THREADS: 돌연변이처럼 여러 프로세스를 함께 돌릴 때 1 로.
    const char* threadsEnv = std::getenv("YR_THREADS");
    const unsigned th = threadsEnv ? unsigned(std::atoi(threadsEnv)) : std::thread::hardware_concurrency() ? std::thread::hardware_concurrency() : 4;
    // 표본은 홀수 보폭이라 낮은 비트가 고루 돕니다(돌연변이 때 빠르게).
    const uint64_t step = full ? 1 : 65521;
    // u32: L 이 2^32 를 밑도는 제수(checked)를 표에 몇 개 더 보탬.
    std::vector<uint32_t> ud = sweepDivisors<uint32_t>();
    int extra = 0;
    for (uint32_t d = 11; d < 100000 && extra < 3; d += 2) { if (ConstDivisor<uint32_t>(d).checked()) { ud.push_back(d); ++extra; } }
    for (uint32_t d : ud) {
        const auto t0 = std::chrono::steady_clock::now();
        const long bad = sweep<uint32_t>(d, step, th);
        CHECK(bad == 0);
        if (full) { std::printf("  u32 d %u%s: %s %.1fs\n", d, ConstDivisor<uint32_t>(d).checked() ? " (checked)" : "", bad ? "FAIL" : "ok", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count()); std::fflush(stdout); }
    }
    for (int32_t d : sweepDivisors<int32_t>()) {
        const auto t0 = std::chrono::steady_clock::now();
        const long bad = sweep<int32_t>(d, step, th);
        CHECK(bad == 0);
        if (full) { std::printf("  i32 d %d: %s %.1fs\n", d, bad ? "FAIL" : "ok", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count()); std::fflush(stdout); }
    }
}

// ---------------------------------------------------------------- 측정
template<class F> static double bestNs(F&& f, size_t ops) {
    double best = 1e30;
    for (int rep = 0; rep < 7; ++rep) {
        const auto t0 = std::chrono::steady_clock::now();
        f();
        const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / double(ops);
        if (ns < best) { best = ns; }
    }
    return best;
}
static volatile uint64_t g_sink = 0;

template<class T, T D> static void benchOne(const char* label, bool bigDividend) {
    constexpr size_t N = 4096, R = 200;
    static T data[N];
    using U = std::make_unsigned_t<T>;
    for (size_t i = 0; i < N; ++i) {
        uint64_t r = rnd();
        if (!bigDividend) { r &= 0x7FFFFFFFull; }          // 빠른 경로 안(64비트도 2^31 미만)
        else if constexpr (sizeof(T) == 8) { r |= 1ull << 62; }   // 64비트: limit 넘음 → 하드웨어 길
        T v = T(r);
        if constexpr (std::is_signed_v<T>) { if (r & 0x100) { v = T(U(0) - U(v)); } }
        data[i] = v;
    }
    volatile T dv = D;
    const T d = dv;
    const ConstDivisor<T> cd(d);
    // 처리량: 서로 무관한 나눗셈을 더함.
    const double hwT = bestNs([&] { U s = 0; for (size_t r = 0; r < R; ++r) { for (size_t i = 0; i < N; ++i) { s += U(data[i] / d); } } g_sink += s; }, N * R);
    const double cT = bestNs([&] { U s = 0; for (size_t r = 0; r < R; ++r) { for (size_t i = 0; i < N; ++i) { s += U(data[i] / D); } } g_sink += s; }, N * R);
    const double cdT = bestNs([&] { U s = 0; for (size_t r = 0; r < R; ++r) { for (size_t i = 0; i < N; ++i) { s += U(cd.div(data[i])); } } g_sink += s; }, N * R);
    // 종속 사슬: 다음 피제수가 앞 몫에 걸림. x = q(x) + base + (i & 0xFF), base 는 피제수 크기를 붙잡아 둠.
    T base = T(0x40000000);
    if constexpr (sizeof(T) == 8) { if (bigDividend) { base = T(U(1) << 62); } }
    const size_t C = N * R;
    const double hwL = bestNs([&] { T x = base; for (size_t i = 0; i < C; ++i) { x = T(U(x / d) + U(base) + U(i & 0xFF)); } g_sink += uint64_t(x); }, C);
    const double cL = bestNs([&] { T x = base; for (size_t i = 0; i < C; ++i) { x = T(U(x / D) + U(base) + U(i & 0xFF)); } g_sink += uint64_t(x); }, C);
    const double cdL = bestNs([&] { T x = base; for (size_t i = 0; i < C; ++i) { x = T(U(cd.div(x)) + U(base) + U(i & 0xFF)); } g_sink += uint64_t(x); }, C);
    std::printf("  %-4s %-26s %-6s | 처리량 hw %5.2f const %5.2f cd %5.2f | 사슬 hw %5.2f const %5.2f cd %5.2f\n",
        sizeof(T) == 4 ? (std::is_signed_v<T> ? "i32" : "u32") : (std::is_signed_v<T> ? "i64" : "u64"), label,
        cd.path() == ConstDivisor<T>::Path::MAGIC ? (cd.checked() ? "MAGIC*" : "MAGIC") : cd.path() == ConstDivisor<T>::Path::POW2 ? "POW2" : "UNIT",
        hwT, cT, cdT, hwL, cL, cdL);
    std::fflush(stdout);
}

#if !defined(YR_SIMD_SCALAR_TEST)
template<class T, T D> static void benchVec(const char* label) {
    constexpr size_t N = 4096, R = 200;
    alignas(16) static T data[N];
    alignas(16) static T out[N];
    for (size_t i = 0; i < N; ++i) { const uint64_t r = rnd(); data[i] = T(std::is_signed_v<T> ? int32_t(uint32_t(r)) : int64_t(uint32_t(r))); }
    volatile T dv = D;
    const T d = dv;
    const ConstDivisor<T> cd(d);
    const double oldT = bestNs([&] { for (size_t r = 0; r < R; ++r) { for (size_t i = 0; i < N; i += 4) { yr::detail::div4(out + i, data + i, d); } g_sink += uint64_t(out[r & (N - 1)]); } }, N * R);
    const double newT = bestNs([&] { for (size_t r = 0; r < R; ++r) { for (size_t i = 0; i < N; i += 4) { yr::simd::div4(out + i, data + i, cd); } g_sink += uint64_t(out[r & (N - 1)]); } }, N * R);
    const double oldM = bestNs([&] { for (size_t r = 0; r < R; ++r) { for (size_t i = 0; i < N; i += 4) { yr::detail::mod4(out + i, data + i, d); } g_sink += uint64_t(out[r & (N - 1)]); } }, N * R);
    const double newM = bestNs([&] { for (size_t r = 0; r < R; ++r) { for (size_t i = 0; i < N; i += 4) { yr::simd::mod4(out + i, data + i, cd); } g_sink += uint64_t(out[r & (N - 1)]); } }, N * R);
    // 사슬: 다음 4칸이 앞 4칸 몫에 걸림. 더하기도 4칸(add4)으로 — 칸별 스칼라 저장 뒤 SIMD 읽기는 store forwarding 이 깨져 사슬을 부풀림.
    const size_t C = N * R / 4;
    alignas(16) T x[4];
    const double oldL = bestNs([&] { for (int j = 0; j < 4; ++j) { x[j] = T(0x40000000 + j); } for (size_t i = 0; i < C; ++i) { yr::detail::div4(x, x, d); yr::simd::add4(x, x, T(0x40000000 + (i & 0xFF))); } g_sink += uint64_t(x[0]); }, C * 4);
    const double newL = bestNs([&] { for (int j = 0; j < 4; ++j) { x[j] = T(0x40000000 + j); } for (size_t i = 0; i < C; ++i) { yr::simd::div4(x, x, cd); yr::simd::add4(x, x, T(0x40000000 + (i & 0xFF))); } g_sink += uint64_t(x[0]); }, C * 4);
    std::printf("  %-4s %-26s | div4 처리량 지금 %5.2f 새 %5.2f | mod4 지금 %5.2f 새 %5.2f | div4 사슬 지금 %5.2f 새 %5.2f (ns/칸)\n",
        std::is_signed_v<T> ? "i32" : "u32", label, oldT, newT, oldM, newM, oldL, newL);
    std::fflush(stdout);
}
#endif

static void bench() {
    std::printf("bench (%s): ns/연산, 7번 중 최소. hw = 런타임 제수 하드웨어 /, const = 컴파일 타임 상수 /, cd = ConstDivisor::div. MAGIC* = checked\n", YR_TEST_SIMD_NAME);
    benchOne<uint32_t, 7>("d=7 (33비트 m)", false);
    benchOne<uint32_t, 10>("d=10", false);
    benchOne<uint32_t, 16>("d=16", false);
    benchOne<uint32_t, 1>("d=1", false);
    benchOne<int32_t, -7>("d=-7", false);
    benchOne<int32_t, 10>("d=10", false);
    benchOne<int32_t, -16>("d=-16", false);
    benchOne<int32_t, -1>("d=-1", false);
    benchOne<uint64_t, 7>("d=7 (|n|<2^31)", false);
    benchOne<uint64_t, 7>("d=7 (n>2^62, 하드웨어 길)", true);
    benchOne<uint64_t, 1000000007>("d=1e9+7", false);
    benchOne<uint64_t, 16>("d=16", false);
    benchOne<int64_t, -7>("d=-7 (|n|<2^31)", false);
    benchOne<int64_t, -7>("d=-7 (|n|>2^62, 하드웨어 길)", true);
    benchOne<int64_t, 1000000007>("d=1e9+7", false);
    benchOne<int64_t, -16>("d=-16", false);
#if !defined(YR_SIMD_SCALAR_TEST)
    benchVec<uint32_t, 7>("d=7 (checked)");
    benchVec<uint32_t, 10>("d=10");
    benchVec<uint32_t, 16>("d=16");
    benchVec<int32_t, -7>("d=-7");
    benchVec<int32_t, 10>("d=10");
    benchVec<int32_t, -16>("d=-16");
#endif
}

int main(int argc, char** argv) {
#if defined(_WIN32)
    AddVectoredExceptionHandler(1, onBreak);
#endif
    const char* mode = argc > 1 ? argv[1] : "";
    if (std::strcmp(mode, "bench") == 0) { bench(); return 0; }
    const bool full = std::strcmp(mode, "full") == 0;
    const auto t0 = std::chrono::steady_clock::now();
    if (!full) {
        testBuild();
        testType<uint32_t>(200);
        testType<int32_t>(200);
        testType<uint64_t>(200);
        testType<int64_t>(200);
        testSimd<uint32_t>();
        testSimd<int32_t>();
    }
    testSweep(full);
    std::printf("%s (%s%s): %ld checks, %ld failed, %.1fs\n", g_failed ? "FAIL" : "OK", YR_TEST_SIMD_NAME, full ? ", full" : "", long(g_checks), long(g_failed),
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    return g_failed ? 1 : 0;
}
