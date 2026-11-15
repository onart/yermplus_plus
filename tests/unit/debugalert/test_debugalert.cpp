// YR_DEBUG_ALERT(yr_log.h) 동작 단위 시험. tests/unit/debugalert/build.bat 이 MSVC(또는 NDK clang)로 직접 빌드합니다(디버그 = NDEBUG 없음, 로그 켬).
//   check     창 없음 → 로그(FAILURE 한 줄, 파일:줄·함수·글)만 남기고 계속, 셈 +1 / 걸린 창에 파일·줄·함수·글이 감, false 면 계속·true 면 그 자리에서 트랩 /
//             여러 스레드 셈 / 디버거 판정.
//   dialog    (Windows) 진짜 오류창 showDebugAlertDialog(src/platform/yr_debug_alert_pc.cpp)를 지켜보는 스레드가 TDM 메시지로 누름:
//             여러 스레드가 같은 자리에서 동시에 알려도 창은 한 번에 하나, "다시 보지 않기"를 고르면 그 자리는 다시 안 뜸(로그·셈은 계속),
//             다른 자리는 뜸, "중단"이면 트랩. 창이 눈에 잠깐 보입니다.
// 디버거를 붙여 돌리면 알림마다 서므로(그것이 맞는 동작) 디버거 없이 돌리십시오.

#include "yr_log.h"

#if defined(_WIN32)
#   define NOMINMAX
#   include <Windows.h>
#   include <CommCtrl.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include "../../../src/core/yr_array.h"

#if defined(_WIN32)
namespace yr { bool showDebugAlertDialog(const char* file, int line, const char* func, const char* text); }   // yr_gui.h 의 선언과 같음
#endif

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); } } while (0)

// ---------------------------------------------------------------- 로그 받는 쪽: FAILURE 줄을 모음

static std::mutex g_logMutex;
static yr::Array<std::string> g_failures;
static void sink(yr::LogLevel level, const char* line, size_t length, void*) {
    if (level != yr::LogLevel::FAILURE) { return; }
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_failures.emplaceBack(line, length);
}
static size_t failureCount() { std::lock_guard<std::mutex> lock(g_logMutex); return g_failures.size(); }
static std::string lastFailure() { std::lock_guard<std::mutex> lock(g_logMutex); return g_failures.empty() ? std::string() : g_failures.back(); }

// ---------------------------------------------------------------- 트랩 세기(Windows: 벡터 예외 처리기가 int3 를 건너뜀)

static std::atomic<long> g_breaks{ 0 };
#if defined(_WIN32)
static LONG CALLBACK onBreak(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_BREAKPOINT) {
        ++g_breaks;
        e->ContextRecord->Rip += 1;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

// ---------------------------------------------------------------- 가짜 창

struct FakeCall { std::string file; int line = 0; std::string func; std::string text; };
static std::atomic<int> g_fakeCalls{ 0 };
static FakeCall g_fakeLast;
static bool g_fakeAnswer = false;
static bool fakeDialog(const char* file, int line, const char* func, const char* text) {
    ++g_fakeCalls;
    g_fakeLast = FakeCall{ file, line, func, text };
    return g_fakeAnswer;
}
static std::atomic<int> g_countingCalls{ 0 };
static bool countingDialog(const char*, int, const char*, const char*) { ++g_countingCalls; return false; }

static int alertHere(int v) {
    YR_DEBUG_ALERT("bad value", v);
    return 0;   // 예외성 리턴
}

static void testNoDialog() {
    CHECK(yr::setDebugAlertDialog(nullptr) == nullptr);
    const uint32_t c0 = yr::debugAlertCount();
    const size_t f0 = failureCount();
    const int line = __LINE__ + 1;
    YR_DEBUG_ALERT("plain", 7, "x");
    CHECK(yr::debugAlertCount() == c0 + 1);
    CHECK(failureCount() == f0 + 1);
    const std::string l = lastFailure();
    const std::string where = std::string("test_debugalert.cpp:") + std::to_string(line) + " testNoDialog: !!! DEBUG ALERT !!! plain 7 x\n";
    CHECK(l.size() >= where.size() && l.compare(l.size() - where.size(), where.size(), where) == 0);
    // 글 없는 알림
    YR_DEBUG_ALERT();
    CHECK(yr::debugAlertCount() == c0 + 2);
    CHECK(lastFailure().find(" testNoDialog: !!! DEBUG ALERT !!!\n") != std::string::npos);
    // 예외성 리턴까지 감
    CHECK(alertHere(3) == 0 && yr::debugAlertCount() == c0 + 3);
}

static void testFakeDialog() {
    const long b0 = g_breaks.load();
    CHECK(yr::setDebugAlertDialog(fakeDialog) == nullptr);
    g_fakeAnswer = false;
    const int line = __LINE__ + 1;
    YR_DEBUG_ALERT("to the dialog", 42);
    CHECK(g_fakeCalls.load() == 1);
    CHECK(g_fakeLast.line == line && g_fakeLast.func == "testFakeDialog" && g_fakeLast.text == "to the dialog 42\n");
    CHECK(g_fakeLast.file.find("test_debugalert.cpp") != std::string::npos);
    CHECK(g_breaks.load() == b0);   // 계속
    const size_t f0 = failureCount();
#if defined(_WIN32)
    g_fakeAnswer = true;   // 중단 → 트랩(처리기가 셈)
    YR_DEBUG_ALERT("break here");
    CHECK(g_fakeCalls.load() == 2 && g_breaks.load() == b0 + 1);
    CHECK(failureCount() == f0 + 1);   // 중단이어도 로그는 먼저
#else
    (void)f0;
#endif
    CHECK(yr::setDebugAlertDialog(nullptr) == fakeDialog);
}

static void testThreads() {
    yr::setDebugAlertDialog(countingDialog);
    const uint32_t c0 = yr::debugAlertCount();
    const size_t f0 = failureCount();
    constexpr int T = 8, N = 500;
    yr::Array<std::thread> ts;
    for (int t = 0; t < T; ++t) { ts.emplaceBack([t] { for (int i = 0; i < N; ++i) { YR_DEBUG_ALERT("thread", t, i); } }); }
    for (std::thread& t : ts) { t.join(); }
    CHECK(yr::debugAlertCount() == c0 + T * N);
    CHECK(failureCount() == f0 + T * N);
    CHECK(g_countingCalls.load() == T * N);
    yr::setDebugAlertDialog(nullptr);
}

static void testDebugger() {
#if defined(_WIN32)
    CHECK(yr::detail::debuggerPresent() == (IsDebuggerPresent() != 0));
#else
    CHECK(!yr::detail::debuggerPresent());   // 디버거 없이 돌림(android·웹은 늘 아님, linux 는 TracerPid 0)
#endif
}

// ---------------------------------------------------------------- 진짜 창(Windows)

#if defined(_WIN32)
struct Watch {
    std::atomic<bool> stop{ false };
    std::atomic<int> seen{ 0 };          // 본 창 수(창마다 한 번)
    std::atomic<int> maxAtOnce{ 0 };     // 한꺼번에 떠 있던 창 수의 최대
    std::atomic<int> notTaskDialog{ 0 }; // MessageBox 로 떨어진 창
    int mode = 0;                        // 0: 계속, 1: 다시 보지 않기 + 계속, 2: 중단
};

struct Found { yr::Array<HWND> list; };
static BOOL CALLBACK collect(HWND h, LPARAM p) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h)) { return TRUE; }
    wchar_t cls[64] = {}, title[64] = {};
    GetClassNameW(h, cls, 64);
    GetWindowTextW(h, title, 64);
    if (std::wcscmp(cls, L"#32770") == 0 && std::wcscmp(title, L"YR_DEBUG_ALERT") == 0) { reinterpret_cast<Found*>(p)->list.pushBack(h); }
    return TRUE;
}

static void watcher(Watch* w) {
    yr::Array<HWND> handled;
    while (!w->stop.load()) {
        Found f;
        EnumWindows(collect, reinterpret_cast<LPARAM>(&f));
        if (int(f.list.size()) > w->maxAtOnce.load()) { w->maxAtOnce = int(f.list.size()); }
        for (HWND h : f.list) {
            bool done = false;
            for (HWND d : handled) { done = done || d == h; }
            if (done) { continue; }
            handled.pushBack(h);
            ++w->seen;
            std::this_thread::sleep_for(std::chrono::milliseconds(150));   // 다른 스레드가 창을 겹쳐 띄울 틈
            Found again;
            EnumWindows(collect, reinterpret_cast<LPARAM>(&again));
            if (int(again.list.size()) > w->maxAtOnce.load()) { w->maxAtOnce = int(again.list.size()); }
            if (!FindWindowExW(h, nullptr, L"DirectUIHWND", nullptr)) {   // TaskDialog 가 아님(MessageBox) → 아니요(계속)
                ++w->notTaskDialog;
                PostMessageW(h, WM_COMMAND, IDNO, 0);
                continue;
            }
            if (w->mode == 1) { SendMessageW(h, TDM_CLICK_VERIFICATION, TRUE, FALSE); }
            PostMessageW(h, TDM_CLICK_BUTTON, w->mode == 2 ? 100 : 101, 0);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

static void fireSite(int threads, std::atomic<int>* go) {   // 이 함수 안의 한 자리(파일:줄 하나)에서 여러 스레드가 동시에
    yr::Array<std::thread> ts;
    for (int t = 0; t < threads; ++t) {
        ts.emplaceBack([go, t] {
            while (go->load() == 0) { std::this_thread::yield(); }
            YR_DEBUG_ALERT("site A from thread", t);
        });
    }
    go->store(1);
    for (std::thread& t : ts) { t.join(); }
}

static void testRealDialog() {
    yr::setDebugAlertDialog(yr::showDebugAlertDialog);
    // 1) 자리 A 를 4 스레드가 동시에: 첫 창에서 "다시 보지 않기" → 나머지는 창 없이 계속(로그·셈은 4)
    {
        Watch w;
        w.mode = 1;
        std::thread wt(watcher, &w);
        const uint32_t c0 = yr::debugAlertCount();
        const size_t f0 = failureCount();
        std::atomic<int> go{ 0 };
        fireSite(4, &go);
        w.stop = true;
        wt.join();
        CHECK(w.notTaskDialog.load() == 0);
        CHECK(w.seen.load() == 1);
        CHECK(w.maxAtOnce.load() == 1);
        CHECK(yr::debugAlertCount() == c0 + 4 && failureCount() == f0 + 4);
        std::printf("  dialog: site A seen %d, at once %d\n", w.seen.load(), w.maxAtOnce.load());
        // 다시 같은 자리: 창 없음
        std::atomic<int> go2{ 0 };
        Watch w2;
        std::thread wt2(watcher, &w2);
        fireSite(2, &go2);
        w2.stop = true;
        wt2.join();
        CHECK(w2.seen.load() == 0);
    }
    // 2) 자리 B 를 3 스레드가 동시에, 계속만: 창 셋이 차례로(겹치지 않게)
    {
        Watch w;
        w.mode = 0;
        std::thread wt(watcher, &w);
        std::atomic<int> go{ 0 };
        yr::Array<std::thread> ts;
        for (int t = 0; t < 3; ++t) {
            ts.emplaceBack([&go, t] { while (go.load() == 0) { std::this_thread::yield(); } YR_DEBUG_ALERT("site B from thread", t); });
        }
        go = 1;
        for (std::thread& t : ts) { t.join(); }
        w.stop = true;
        wt.join();
        CHECK(w.notTaskDialog.load() == 0);
        CHECK(w.seen.load() == 3);
        CHECK(w.maxAtOnce.load() == 1);
        std::printf("  dialog: site B seen %d, at once %d\n", w.seen.load(), w.maxAtOnce.load());
    }
    // 3) 자리 C 에서 "중단" → 트랩
    {
        Watch w;
        w.mode = 2;
        std::thread wt(watcher, &w);
        const long b0 = g_breaks.load();
        YR_DEBUG_ALERT("site C: press break");
        w.stop = true;
        wt.join();
        CHECK(w.seen.load() == 1 && g_breaks.load() == b0 + 1);
    }
    yr::setDebugAlertDialog(nullptr);
}
#endif

int main(int argc, char** argv) {
#if defined(_WIN32)
    AddVectoredExceptionHandler(1, onBreak);
#endif
    yr::setLogSink(sink, nullptr);
    if (yr::detail::debuggerPresent()) { std::printf("note: a debugger is attached - every alert breaks\n"); }
    testDebugger();
    testNoDialog();
    testFakeDialog();
    testThreads();
#if defined(_WIN32)
    if (argc > 1 && std::strcmp(argv[1], "dialog") == 0) { testRealDialog(); }
#else
    (void)argc; (void)argv;
#endif
    yr::setLogSink(nullptr, nullptr);
    std::printf("%s: %d checks, %d failed, %u alerts, %ld breaks\n", g_failed ? "FAIL" : "OK", g_checks, g_failed, yr::debugAlertCount(), g_breaks.load());
    return g_failed ? 1 : 0;
}
