// yr_log(src/core/yr_log.h·.cpp) 단위 시험. tests/unit/log/build.bat 이 MSVC 로 직접 빌드합니다(로그 켬, NDEBUG 없음).
//   format    OStringStream 의 꼴: 정수(부호·크기·0·끝값), float·double(기본 정밀도 6, std::ostream 과 같은 꼴), bool(1/0),
//             char·signed/unsigned char(글자로), C 문자열, StringView·String, 포인터(MSVC 꼴), 길게 이어 붙이기.
//   fold      toString·detail::compose: 공백으로 잇기, 끝 줄바꿈, 인자 없음, _repr 이 있는 타입.
//   macros    받는 쪽(setLogSink)으로 LOGHERE·LOGWITH·LOGRAW·YR_LOG·LOGWARN·LOGERROR 의 줄·수준·길이·user, 받는 쪽 바꾸기·떼기,
//             YR_LOG 의 1024 바이트 자름.
//   alert     YR_DEBUG_ALERT: 창 없음 → FAILURE 한 줄 남기고 계속, 셈 +1(창·스레드는 tests/unit/debugalert 가 봄).
// 디버거를 붙이면 알림마다 서므로 그때는 alert 부분을 건너뜁니다.

#include "yr_log.h"

#include <cfloat>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include "../../../src/core/yr_string.h"

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); } } while (0)

// 글이 정확히 같은지(길이까지, 안의 NUL 도). 다르면 실제 글을 보여 줌.
static void expectStr(const yr::String& got, const char* want, size_t wantLen, int line) {
    ++g_checks;
    if (got.size() == wantLen && std::memcmp(got.data(), want, wantLen) == 0) { return; }
    ++g_failed;
    std::printf("FAIL test_log.cpp:%d: got [%.*s] (%zu), want [%.*s] (%zu)\n", line, int(got.size()), got.data(), got.size(), int(wantLen), want, wantLen);
    std::fflush(stdout);
}
#define EXPECT_STR(got, want) expectStr((got), (want), sizeof(want) - 1, __LINE__)

// OStringStream 에 하나를 넣고 꺼냄
template<class T>
static yr::String one(const T& v) {
    yr::OStringStream os;
    os << v;
    return os.str();
}

// ---------------------------------------------------------------- 받는 쪽: 마지막 줄을 모음

struct Captured {
    int calls = 0;
    yr::LogLevel level = yr::LogLevel::INFO;
    yr::String line;
    size_t length = 0;
    bool lengthMatches = true;   // length == strlen(line)
    void* user = nullptr;
};
static Captured g_cap;
static void sink(yr::LogLevel level, const char* line, size_t length, void* user) {
    ++g_cap.calls;
    g_cap.level = level;
    g_cap.line = yr::String(line, length);
    g_cap.length = length;
    g_cap.lengthMatches = g_cap.lengthMatches && length == std::strlen(line);
    g_cap.user = user;
}
static int g_otherCalls = 0;
static void otherSink(yr::LogLevel, const char*, size_t, void*) { ++g_otherCalls; }

// ---------------------------------------------------------------- 꼴

static void testIntegers() {
    EXPECT_STR(one(0), "0");
    EXPECT_STR(one(-1), "-1");
    EXPECT_STR(one(42), "42");
    EXPECT_STR(one(INT_MAX), "2147483647");
    EXPECT_STR(one(INT_MIN), "-2147483648");
    EXPECT_STR(one(0u), "0");
    EXPECT_STR(one(UINT_MAX), "4294967295");
    EXPECT_STR(one(short(-32768)), "-32768");
    EXPECT_STR(one(short(32767)), "32767");
    EXPECT_STR(one((unsigned short)65535), "65535");
    EXPECT_STR(one(LONG_MIN), "-2147483648");   // Windows 의 long 은 32 비트
    EXPECT_STR(one(ULONG_MAX), "4294967295");
    EXPECT_STR(one(LLONG_MIN), "-9223372036854775808");
    EXPECT_STR(one(LLONG_MAX), "9223372036854775807");
    EXPECT_STR(one(0ull), "0");
    EXPECT_STR(one(ULLONG_MAX), "18446744073709551615");
    EXPECT_STR(one(INT64_MIN), "-9223372036854775808");
    EXPECT_STR(one(UINT64_MAX), "18446744073709551615");
    EXPECT_STR(one(size_t(123456789012345ull)), "123456789012345");
    // 8 비트 정수는 std::ostream 처럼 글자로 나감(숫자가 아님)
    EXPECT_STR(one(int8_t(65)), "A");
    EXPECT_STR(one(uint8_t(66)), "B");
    EXPECT_STR(one(uint8_t(0)), "\0");          // NUL 한 바이트가 그대로 들어감
    EXPECT_STR(one(int(uint8_t(200))), "200");  // 숫자로 보려면 넓혀서
}

static void testFloats() {
    EXPECT_STR(one(0.0), "0");
    EXPECT_STR(one(-0.0), "-0");
    EXPECT_STR(one(1.0), "1");
    EXPECT_STR(one(1.5f), "1.5");
    EXPECT_STR(one(-2.25), "-2.25");
    EXPECT_STR(one(0.1f), "0.1");
    EXPECT_STR(one(0.1), "0.1");
    EXPECT_STR(one(1.0 / 3.0), "0.333333");     // 기본 정밀도 6(유효 숫자)
    EXPECT_STR(one(3.14159265358979), "3.14159");
    EXPECT_STR(one(100000.0), "100000");
    EXPECT_STR(one(1000000.0), "1e+06");
    EXPECT_STR(one(123456789.0), "1.23457e+08");
    EXPECT_STR(one(1e-5), "1e-05");
    EXPECT_STR(one(0.0001), "0.0001");
    EXPECT_STR(one(1e20f), "1e+20");
    EXPECT_STR(one(FLT_MAX), "3.40282e+38");
    EXPECT_STR(one(FLT_MIN), "1.17549e-38");
    EXPECT_STR(one(DBL_MAX), "1.79769e+308");
    EXPECT_STR(one(DBL_MIN), "2.22507e-308");
    EXPECT_STR(one(std::numeric_limits<double>::denorm_min()), "4.94066e-324");
    EXPECT_STR(one(std::numeric_limits<double>::infinity()), "inf");
    EXPECT_STR(one(-std::numeric_limits<float>::infinity()), "-inf");
    EXPECT_STR(one(std::numeric_limits<double>::quiet_NaN()), "nan");
    EXPECT_STR(one(2.5L), "2.5");               // long double(MSVC 는 double 과 같음)
}

static void testBoolCharText() {
    EXPECT_STR(one(true), "1");                 // boolalpha 아님
    EXPECT_STR(one(false), "0");
    EXPECT_STR(one('a'), "a");
    EXPECT_STR(one(' '), " ");
    EXPECT_STR(one((signed char)'z'), "z");
    EXPECT_STR(one((unsigned char)'Z'), "Z");
    EXPECT_STR(one("hello"), "hello");
    EXPECT_STR(one(""), "");
    char buf[] = "mutable";
    EXPECT_STR(one(static_cast<char*>(buf)), "mutable");
    EXPECT_STR(one(u8"한글"), "\xED\x95\x9C\xEA\xB8\x80");   // UTF-8 바이트 그대로
    EXPECT_STR(one(yr::StringView("abcdef", 3)), "abc");     // 길이만큼(끝 NUL 없어도 됨)
    EXPECT_STR(one(yr::StringView()), "");
    EXPECT_STR(one(yr::StringView("a\0b", 3)), "a\0b");      // 안의 NUL 도 길이만큼
    const yr::String s("string");
    EXPECT_STR(one(s), "string");
    const yr::String longS("0123456789012345678901234567890123456789");   // 힙 String
    EXPECT_STR(one(longS), "0123456789012345678901234567890123456789");
    EXPECT_STR(one(yr::String()), "");
}

static void testPointers() {
#if defined(_MSC_VER) && defined(_WIN64)
    // MSVC STL 의 %p 꼴: 0x 없이 대문자 16 자리
    EXPECT_STR(one(reinterpret_cast<const void*>(uintptr_t(0x1234abcd))), "000000001234ABCD");
    EXPECT_STR(one(static_cast<const void*>(nullptr)), "0000000000000000");
    int x = 0;
    int* px = &x;   // T* 는 bool 이 아니라 const void* 로 감
    CHECK(one(px).size() == 16);
    CHECK(one(px) == one(static_cast<const void*>(px)));
#else
    CHECK(one(static_cast<const void*>(nullptr)).size() > 0);
#endif
}

static void testStream() {
    yr::OStringStream os;
    EXPECT_STR(os.str(), "");
    os << 1 << ' ' << 2.5 << " x" << true << yr::StringView("yz") << -7ll;
    EXPECT_STR(os.str(), "1 2.5 x1yz-7");
    EXPECT_STR(os.str(), "1 2.5 x1yz-7");       // str() 는 비우지 않음
    // 길게: 작은 String 칸을 넘어 힙으로
    yr::OStringStream big;
    for (int i = 0; i < 1000; ++i) { big << i << ','; }
    const yr::String b = big.str();
    size_t want = 0;
    for (int i = 0; i < 1000; ++i) { want += (i < 10 ? 1 : i < 100 ? 2 : 3) + 1; }
    CHECK(b.size() == want);
    CHECK(b.startsWith("0,1,2,") && b.endsWith(",998,999,"));
}

// ---------------------------------------------------------------- 잇기

struct Vec2 {
    int x, y;
    void _repr(yr::OStringStream& os) const { os << '(' << x << ", " << y << ')'; }
};
struct Plain { int v; };
static yr::OStringStream& operator<<(yr::OStringStream& os, const Plain& p) { return os << "Plain" << p.v; }

static void testFold() {
    EXPECT_STR(yr::toString(), "\n");
    EXPECT_STR(yr::toString(5), "5\n");
    EXPECT_STR(yr::toString(1, 2, 3), "1 2 3\n");
    EXPECT_STR(yr::toString(-1, 2u, 3.5, 0.25f, true, 'c', "str", yr::StringView("sv"), yr::String("S"), ULLONG_MAX, LLONG_MIN),
               "-1 2 3.5 0.25 1 c str sv S 18446744073709551615 -9223372036854775808\n");
    EXPECT_STR(yr::toString("", ""), " \n");    // 빈 글 사이에도 공백 하나
    EXPECT_STR(yr::toString("a", "", "b"), "a  b\n");
    EXPECT_STR(yr::toString('\n'), "\n\n");
    // _repr 이 있으면 그것으로, 없으면 << 로
    EXPECT_STR(yr::toString(Vec2{ 3, -4 }, 1), "(3, -4) 1\n");
    EXPECT_STR(yr::toString(Plain{ 9 }, Vec2{ 0, 0 }), "Plain9 (0, 0)\n");
    // compose: "파일:줄 함수: a b c\n", 인자 없으면 ": " 없이
    EXPECT_STR(yr::detail::compose("f.cpp", 12, "fn", 1, "two"), "f.cpp:12 fn: 1 two\n");
    EXPECT_STR(yr::detail::compose("f.cpp", 0, "fn"), "f.cpp:0 fn\n");
    EXPECT_STR(yr::detail::compose("", -3, "", 'x'), ":-3 : x\n");
}

// ---------------------------------------------------------------- 매크로(받는 쪽으로)

// __FILE__ 은 컴파일러에 넘긴 경로(전체 경로). 줄 앞부분 = __FILE__ 그대로, 뒷부분 = ":줄 함수..." 를 봄.
static yr::String whereTail(int line, const char* rest) {
    return yr::String(":") + yr::String::number(line) + rest;
}

static void testMacros() {
    int marker = 0;
    void* prevUser = &marker;
    CHECK(yr::setLogSink(sink, &marker, &prevUser) == nullptr);
    CHECK(prevUser == nullptr);
    g_cap = Captured{};

    int line = __LINE__ + 1;
    LOGHERE;
    CHECK(g_cap.calls == 1 && g_cap.level == yr::LogLevel::INFO && g_cap.user == &marker);
    CHECK(g_cap.line.startsWith(__FILE__) && g_cap.line.endsWith(whereTail(line, " testMacros\n")));
    CHECK(g_cap.line.size() == std::strlen(__FILE__) + whereTail(line, " testMacros\n").size());

    line = __LINE__ + 1;
    LOGWITH("value", 7, -1.5, true);
    CHECK(g_cap.calls == 2 && g_cap.level == yr::LogLevel::INFO);
    CHECK(g_cap.line.startsWith(__FILE__) && g_cap.line.endsWith(whereTail(line, " testMacros: value 7 -1.5 1\n")));

    LOGRAW("raw", 1, 2);
    CHECK(g_cap.calls == 3 && g_cap.level == yr::LogLevel::INFO);
    EXPECT_STR(g_cap.line, "raw 1 2\n");
    LOGRAW(Vec2{ 1, 2 });
    EXPECT_STR(g_cap.line, "(1, 2)\n");

    YR_LOG("%d-%s-%u-%.2f", -5, "x", 7u, 0.25);
    CHECK(g_cap.calls == 5 && g_cap.level == yr::LogLevel::INFO);
    EXPECT_STR(g_cap.line, "-5-x-7-0.25");     // printf 꼴은 줄바꿈을 붙이지 않음

    line = __LINE__ + 1;
    LOGWARN("warn", 1);
    CHECK(g_cap.calls == 6 && g_cap.level == yr::LogLevel::WARNING);
    CHECK(g_cap.line.endsWith(whereTail(line, " testMacros: warn 1\n")));
    line = __LINE__ + 1;
    LOGERROR("err", 2);
    CHECK(g_cap.calls == 7 && g_cap.level == yr::LogLevel::FAILURE);
    CHECK(g_cap.line.endsWith(whereTail(line, " testMacros: err 2\n")));

    // YR_LOG 는 1024 바이트(끝 NUL 포함)에서 자름
    static char longText[2001];
    for (int i = 0; i < 2000; ++i) { longText[i] = char('a' + i % 26); }
    longText[2000] = '\0';
    YR_LOG("%s", longText);
    CHECK(g_cap.calls == 8 && g_cap.length == 1023 && g_cap.line.size() == 1023);
    CHECK(std::memcmp(g_cap.line.data(), longText, 1023) == 0);
    YR_LOG("%s", "");
    CHECK(g_cap.calls == 9 && g_cap.length == 0);
    CHECK(g_cap.lengthMatches);

    // 받는 쪽 바꾸기: 앞의 것과 그 user 를 돌려줌
    int other = 0;
    CHECK(yr::setLogSink(otherSink, &other, &prevUser) == sink);
    CHECK(prevUser == &marker);
    LOGRAW("to other");
    CHECK(g_otherCalls == 1 && g_cap.calls == 9);
    // 떼기: 더는 불리지 않음(previousUser 는 nullptr 이어도 됨)
    CHECK(yr::setLogSink(nullptr, nullptr) == otherSink);
    LOGRAW("nobody");
    CHECK(g_otherCalls == 1 && g_cap.calls == 9);
    CHECK(yr::setLogSink(nullptr, nullptr) == nullptr);
}

static void testPrintfRounding() {
    // YR_LOG 는 vsnprintf 그대로: 반올림·%p 처럼 CRT 마다 다를 수 있는 꼴은 같은 CRT 의 snprintf 와 같은 글인지로 봄.
    g_cap = Captured{};
    yr::setLogSink(sink, nullptr);
    char want[128];
    std::snprintf(want, sizeof(want), "%.2f|%g|%lld|%llu|%p", 0.125, 1e-7, LLONG_MIN, ULLONG_MAX, static_cast<const void*>(nullptr));
    YR_LOG("%.2f|%g|%lld|%llu|%p", 0.125, 1e-7, LLONG_MIN, ULLONG_MAX, static_cast<const void*>(nullptr));
    CHECK(g_cap.calls == 1 && g_cap.line == want);
    yr::setLogSink(nullptr, nullptr);
}

// ---------------------------------------------------------------- 알림(창 없음)

static void testAlert() {
    if (yr::detail::debuggerPresent()) { std::printf("note: a debugger is attached - alert part skipped\n"); return; }
    CHECK(yr::setDebugAlertDialog(nullptr) == nullptr);   // 시험에서는 창을 걸지 않음 → 로그만 남기고 계속
    yr::setLogSink(sink, nullptr);
    g_cap = Captured{};
    const uint32_t c0 = yr::debugAlertCount();
    const int line = __LINE__ + 1;
    YR_DEBUG_ALERT("bad", 3, 2.5);
    CHECK(yr::debugAlertCount() == c0 + 1);
    CHECK(g_cap.calls == 1 && g_cap.level == yr::LogLevel::FAILURE);
    CHECK(g_cap.line.startsWith(__FILE__) && g_cap.line.endsWith(whereTail(line, " testAlert: !!! DEBUG ALERT !!! bad 3 2.5\n")));
    YR_DEBUG_ALERT();
    CHECK(yr::debugAlertCount() == c0 + 2);
    CHECK(g_cap.line.endsWith(" testAlert: !!! DEBUG ALERT !!!\n"));
    int reached = 0;
    for (int i = 0; i < 10; ++i) { YR_DEBUG_ALERT("loop", i); ++reached; }   // 멈추지 않고 다음 줄로
    CHECK(reached == 10 && yr::debugAlertCount() == c0 + 12 && g_cap.calls == 12);
    CHECK(g_cap.line.endsWith(" testAlert: !!! DEBUG ALERT !!! loop 9\n"));
    yr::setLogSink(nullptr, nullptr);
    // 받는 쪽이 없어도 셈은 감
    YR_DEBUG_ALERT("no sink");
    CHECK(yr::debugAlertCount() == c0 + 13 && g_cap.calls == 12);
}

int main() {
    testIntegers();
    testFloats();
    testBoolCharText();
    testPointers();
    testStream();
    testFold();
    testMacros();
    testPrintfRounding();
    testAlert();
    std::printf("%s: %d checks, %d failed, %u alerts\n", g_failed ? "FAIL" : "OK", g_checks, g_failed, yr::debugAlertCount());
    return g_failed ? 1 : 0;
}
