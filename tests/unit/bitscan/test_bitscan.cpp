// yr_system.h·yr_system.cpp(노드 BIT_SCAN) CPU 단위 시험. tests/unit/bitscan/build.bat 이 MSVC 로 직접 빌드합니다(YR_PLATFORM_WINDOWS 로 고해상도 타이머 갈래).
//   countTrailingZeros(uint64_t — 내놓은 폭은 이것 하나): 0 → 64, 1, 홑 비트 64 개, 모두 1, 위 k 비트만 1, 씨앗 난수 —
//     한 비트씩 훑는 고리 기준과 견줌. 하드웨어가 없을 때의 대체 detail::countTrailingZerosPortable 도 0 이 아닌 값에서 같이 견줌.
//   sleepFor·sleepUntil: 잔 시간이 적어도 요청만큼인지만 봄(위 한계는 보지 않음 — 기계가 시끄러움). 0·음수 길이·지난 시각은 곧 돌아옴.
//     잠 합계는 0.5 초 아래로.

#include "yr_system.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace yr;

// ---------------------------------------------------------------- 시험 틀

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static uint64_t g_rng = 0x2545F4914F6CDD1Dull;
static uint64_t rnd() {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return g_rng;
}

// 기준: 아래 비트부터 한 자리씩
static int refCtz(uint64_t x) {
    int n = 0;
    while (n < 64 && ((x >> n) & 1u) == 0) { ++n; }
    return n;
}

static void checkOne(uint64_t x) {
    const int want = refCtz(x);
    CHECK(countTrailingZeros(x) == want);
    if (x != 0) { CHECK(detail::countTrailingZerosPortable(x) == want); }
}

// ---------------------------------------------------------------- 비트

static void testBits() {
    CHECK(countTrailingZeros(0) == 64);   // 헤더가 정한 값
    checkOne(0);
    checkOne(1);
    checkOne(~uint64_t(0));
    for (int i = 0; i < 64; ++i) {
        const uint64_t bit = uint64_t(1) << i;
        CHECK(countTrailingZeros(bit) == i);
        checkOne(bit);
        checkOne(~uint64_t(0) << i);          // 위 64 − i 비트가 1
        checkOne(bit | (uint64_t(1) << 63));  // 맨 위와 함께
        checkOne(bit - 1);                    // 아래 i 비트가 1(i = 0 이면 0)
    }
    for (int i = 0; i < 200000; ++i) {
        const uint64_t r = rnd();
        checkOne(r);
        // 아래 비트를 지워 큰 ctz 도 고루
        const int s = int(rnd() % 64u);
        checkOne(r & (~uint64_t(0) << s));
    }
}

// ---------------------------------------------------------------- 잠

static void testSleep() {
    // 0·음수는 곧 돌아옴(잠의 하한만 보므로 돌아오기만 하면 됨)
    sleepFor(Duration::zero());
    sleepFor(-Duration::ms(5));
    sleepUntil(TimePoint::now() - Duration::ms(5));
    CHECK(true);

    static const int64_t US[] = { 50, 500, 1000, 2000, 5000, 16000, 30000 };   // 합 약 55 ms
    Duration total;
    for (int64_t us : US) {
        const Duration want = Duration::us(us);
        const TimePoint t0 = TimePoint::now();
        sleepFor(want);
        const Duration got = TimePoint::now() - t0;
        if (got < want) { std::printf("  sleepFor %lld us: %lld ns\n", static_cast<long long>(us), static_cast<long long>(got.nanoseconds())); }
        CHECK(got >= want);
        total += got;
    }
    for (int64_t us : US) {
        const TimePoint t0 = TimePoint::now();
        const TimePoint until = t0 + Duration::us(us);
        sleepUntil(until);
        const TimePoint t1 = TimePoint::now();
        if (t1 < until) { std::printf("  sleepUntil +%lld us: %lld ns early\n", static_cast<long long>(us), static_cast<long long>((until - t1).nanoseconds())); }
        CHECK(t1 >= until);
        total += t1 - t0;
    }
    // 다른 스레드에서도(스레드마다 타이머)
    Duration otherGot;
    std::thread th([&otherGot] {
        const TimePoint t0 = TimePoint::now();
        sleepFor(Duration::ms(3));
        otherGot = TimePoint::now() - t0;
    });
    th.join();
    CHECK(otherGot >= Duration::ms(3));
    std::printf("  sleep total %.1f ms\n", (total + otherGot).seconds() * 1e3);
}

int main() {
    testBits();
    testSleep();
    std::printf("bitscan: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
