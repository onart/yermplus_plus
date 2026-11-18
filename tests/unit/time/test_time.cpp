// yr_time.h·yr_time.cpp(spec-24 SD, 노드 TIME) CPU 단위 시험. tests/unit/time/build.bat 이 MSVC 로 직접 빌드합니다.
//   Duration: ns·us·ms·s·fromSeconds 로 만들기, nanoseconds·microseconds·milliseconds·seconds 로 읽기(0 쪽 자름 — 음수 포함),
//             + − 단항− ×(양쪽) ÷정수 ÷길이 % += −=, 비교 여섯. 대부분 static_assert(constexpr), 씨앗 난수로 정수 기준과 견줌.
//   TimePoint: 기본값·sinceEpoch 왕복, 시각 ± 길이, 시각 − 시각 = Duration, 비교.
//              now() 를 여러 번 불러 줄지 않음(단조), 언젠가는 늘어남, 두 now 의 차가 0 이상의 Duration.

#include "yr_time.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <type_traits>

using namespace yr;

// ---------------------------------------------------------------- 시험 틀

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static uint64_t g_rng = 0xD1B54A32D192ED03ull;
static uint64_t rnd() {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return g_rng;
}

// ---------------------------------------------------------------- Duration(컴파일 때)

static_assert(std::is_trivially_copyable<Duration>::value && sizeof(Duration) == 8, "Duration 은 int64 하나");
static_assert(std::is_trivially_copyable<TimePoint>::value && sizeof(TimePoint) == 8, "TimePoint 는 Duration 하나");
static_assert(Duration().nanoseconds() == 0 && Duration::zero().nanoseconds() == 0, "기본값 0");
static_assert(Duration::ns(7).nanoseconds() == 7, "ns");
static_assert(Duration::us(7).nanoseconds() == 7000, "us");
static_assert(Duration::ms(7).nanoseconds() == 7000000, "ms");
static_assert(Duration::s(7).nanoseconds() == 7000000000ll, "s");
static_assert(Duration::s(-3).nanoseconds() == -3000000000ll, "음수 s");
// 0 쪽으로 자름
static_assert(Duration::ns(1999).microseconds() == 1 && Duration::ns(-1999).microseconds() == -1, "us 자름");
static_assert(Duration::ns(1999999).milliseconds() == 1 && Duration::ns(-1999999).milliseconds() == -1, "ms 자름");
static_assert(Duration::ns(999).microseconds() == 0 && Duration::ns(-999).microseconds() == 0, "1 us 아래");
static_assert(Duration::fromSeconds(1.5).nanoseconds() == 1500000000ll, "fromSeconds");
static_assert(Duration::fromSeconds(2.9e-9).nanoseconds() == 2 && Duration::fromSeconds(-2.9e-9).nanoseconds() == -2, "fromSeconds 자름");
static_assert(Duration::fromSeconds(0.0).nanoseconds() == 0, "fromSeconds 0");
// 산술
static_assert((Duration::ms(1) + Duration::us(5)).nanoseconds() == 1005000, "+");
static_assert((Duration::ms(1) - Duration::us(5)).nanoseconds() == 995000, "-");
static_assert((-Duration::ns(4)).nanoseconds() == -4, "단항 -");
static_assert((Duration::ns(4) * 3).nanoseconds() == 12 && (3 * Duration::ns(4)).nanoseconds() == 12, "× 양쪽");
static_assert((Duration::ns(10) / 3).nanoseconds() == 3 && (Duration::ns(-10) / 3).nanoseconds() == -3, "÷ 정수 자름");
static_assert(Duration::ms(10) / Duration::ms(3) == 3 && Duration::ms(-10) / Duration::ms(3) == -3, "÷ 길이 자름");
static_assert((Duration::ms(10) % Duration::ms(3)).nanoseconds() == 1000000, "%");
static_assert((Duration::ms(-10) % Duration::ms(3)).nanoseconds() == -1000000, "% 음수(C++ 나머지 부호)");
// 비교
static_assert(Duration::us(1000) == Duration::ms(1) && Duration::us(999) != Duration::ms(1), "== !=");
static_assert(Duration::ns(1) < Duration::ns(2) && !(Duration::ns(2) < Duration::ns(2)), "<");
static_assert(Duration::ns(2) <= Duration::ns(2) && !(Duration::ns(3) <= Duration::ns(2)), "<=");
static_assert(Duration::ns(3) > Duration::ns(2) && !(Duration::ns(2) > Duration::ns(2)), ">");
static_assert(Duration::ns(2) >= Duration::ns(2) && !(Duration::ns(1) >= Duration::ns(2)), ">=");
static_assert(-Duration::s(1) < Duration::zero(), "음수 < 0");
// TimePoint(컴파일 때)
static_assert(TimePoint().sinceEpoch() == Duration::zero(), "TimePoint 기본값");
static_assert(TimePoint::sinceEpoch(Duration::ms(5)).sinceEpoch() == Duration::ms(5), "sinceEpoch 왕복");
static_assert(TimePoint::sinceEpoch(Duration::ms(5)) - TimePoint::sinceEpoch(Duration::ms(2)) == Duration::ms(3), "시각 − 시각");
static_assert(std::is_same<decltype(TimePoint() - TimePoint()), Duration>::value, "시각 − 시각 은 Duration");
static_assert(std::is_same<decltype(TimePoint() + Duration()), TimePoint>::value, "시각 + 길이 는 TimePoint");
static_assert((TimePoint::sinceEpoch(Duration::ms(5)) + Duration::ms(1)).sinceEpoch() == Duration::ms(6), "시각 + 길이");
static_assert((TimePoint::sinceEpoch(Duration::ms(5)) - Duration::ms(7)).sinceEpoch() == Duration::ms(-2), "시각 − 길이");

// ---------------------------------------------------------------- Duration(실행 때, 난수)

static void testDurationRandom() {
    for (int i = 0; i < 20000; ++i) {
        // ±2^40 ns(약 18 분) 안: 곱·합이 넘치지 않는 범위
        const int64_t a = int64_t(rnd() % (uint64_t(1) << 41)) - (int64_t(1) << 40);
        int64_t b = int64_t(rnd() % (uint64_t(1) << 41)) - (int64_t(1) << 40);
        if (b == 0) { b = 1; }
        const int64_t k = int64_t(rnd() % 2001u) - 1000;
        const Duration da = Duration::ns(a), db = Duration::ns(b);
        CHECK((da + db).nanoseconds() == a + b);
        CHECK((da - db).nanoseconds() == a - b);
        CHECK((-da).nanoseconds() == -a);
        CHECK((da * k).nanoseconds() == a * k && (k * da).nanoseconds() == a * k);
        if (k != 0) { CHECK((da / k).nanoseconds() == a / k); }
        CHECK(da / db == a / b);
        CHECK((da % db).nanoseconds() == a % b);
        CHECK(da.microseconds() == a / 1000);
        CHECK(da.milliseconds() == a / 1000000);
        CHECK(da.seconds() == double(a) * 1e-9);
        CHECK((da == db) == (a == b));
        CHECK((da != db) == (a != b));
        CHECK((da < db) == (a < b));
        CHECK((da <= db) == (a <= b));
        CHECK((da > db) == (a > b));
        CHECK((da >= db) == (a >= b));
        Duration c = da;
        c += db;
        CHECK(c.nanoseconds() == a + b);
        c -= db;
        CHECK(c == da);
        // 단위 만들기·읽기 왕복
        const int64_t u = a / 1000000;   // ±약 1.1e6
        CHECK(Duration::us(u).nanoseconds() == u * 1000 && Duration::us(u).microseconds() == u);
        CHECK(Duration::ms(u).nanoseconds() == u * 1000000 && Duration::ms(u).milliseconds() == u);
        CHECK(Duration::s(u / 1000).nanoseconds() == (u / 1000) * 1000000000ll);
        // 몫·나머지 항등식
        CHECK((da / db) * db + (da % db) == da);
    }
    // seconds(): 실수 초(1e-9 곱이라 마지막 자리 반올림 차이만 허용)
    CHECK(Duration::ms(1500).seconds() > 1.5 - 1e-12 && Duration::ms(1500).seconds() < 1.5 + 1e-12);
    CHECK(Duration::ms(-250).seconds() > -0.25 - 1e-12 && Duration::ms(-250).seconds() < -0.25 + 1e-12);
    // fromSeconds: 정수 나노초가 정확히 나오는 값들(2 의 거듭제곱 분수와 정수)
    CHECK(Duration::fromSeconds(0.25).nanoseconds() == 250000000);
    CHECK(Duration::fromSeconds(-0.25).nanoseconds() == -250000000);
    CHECK(Duration::fromSeconds(3600.0).nanoseconds() == 3600ll * 1000000000ll);
    CHECK(Duration::fromSeconds(1e-10).nanoseconds() == 0);
    CHECK(Duration::fromSeconds(-1e-10).nanoseconds() == 0);
    for (int i = 0; i < 2000; ++i) {
        const double sec = (double(rnd() % 2000001u) - 1000000.0) * 1e-3;   // ±1000 초, 1 ms 격자
        const int64_t n = Duration::fromSeconds(sec).nanoseconds();
        CHECK(n == int64_t(sec * 1e9));
        // 0 쪽 자름이므로 |n| ≤ |sec·1e9|, 차이 1 ns 미만
        const double exact = sec * 1e9;
        CHECK((exact >= 0 ? double(n) <= exact && exact - double(n) < 1.0 : double(n) >= exact && double(n) - exact < 1.0));
    }
}

// ---------------------------------------------------------------- TimePoint

static void testTimePoint() {
    TimePoint t = TimePoint::sinceEpoch(Duration::s(10));
    t += Duration::ms(250);
    CHECK(t.sinceEpoch() == Duration::ms(10250));
    t -= Duration::s(11);
    CHECK(t.sinceEpoch() == Duration::ms(-750));
    const TimePoint a = TimePoint::sinceEpoch(Duration::ns(1)), b = TimePoint::sinceEpoch(Duration::ns(2));
    CHECK(a < b && a <= b && b > a && b >= a && a != b && !(a == b) && a <= a && a >= a && a == a);
    CHECK(b - a == Duration::ns(1) && a - b == Duration::ns(-1));
    CHECK(a + (b - a) == b);

    // now(): 단조(줄지 않음)
    const TimePoint first = TimePoint::now();
    TimePoint prev = first;
    int decreases = 0;
    for (int i = 0; i < 200000; ++i) {
        const TimePoint cur = TimePoint::now();
        if (cur < prev) { ++decreases; }
        prev = cur;
    }
    CHECK(decreases == 0);
    CHECK(prev >= first);
    // 언젠가는 늘어남(상한 있는 고리)
    bool advanced = prev > first;
    for (int i = 0; i < 10000000 && !advanced; ++i) { advanced = TimePoint::now() > first; }
    CHECK(advanced);
    const Duration d = TimePoint::now() - first;
    CHECK(d > Duration::zero());
    CHECK(d < Duration::s(60));   // 몇 백 ms 안에 끝나는 고리이니 터무니없는 값이 아님(기원·단위 어긋남 확인)
    // 시계 기원이 0 둘레가 아님은 보장하지 않으므로 값 자체는 보지 않음. 차는 한 실행 안에서 뜻이 있음.
}

int main() {
    testDurationRandom();
    testTimePoint();
    std::printf("time: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
