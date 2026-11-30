// yr_mutex.h·yr_mutex.cpp(spec-24 SD, 노드 MUTEX) CPU 단위 시험. tests/unit/mutex/build.bat 이 MSVC 로 직접 빌드합니다.
//   Mutex: 복사·이동 없음(static_assert). 스레드 여럿이 LockGuard 아래에서 같은 셈(원자 아님)을 올림 → 끝 값이 정확히 맞음,
//          잠근 안에 동시에 들어온 스레드가 하나뿐(들어온 수를 원자로 셈).
//   tryLock: 다른 스레드가 쥐고 있으면 false(기다리지 않음), 놓은 뒤엔 true. tryLock 만으로 도는 셈도 정확히 맞음.
//   LockGuard<M>: 아무것도 안 하는 대역 M 으로 lock·unlock 이 범위 시작·끝에 한 번씩 불림, 템플릿 인수 추론(LockGuard g(m);).
//   RecursiveMutex(spec-36 THa): 같은 스레드가 세 겹으로 잡음 → 다 풀 때까지 다른 스레드의 tryLock false, 겹쳐 잡는 경합 셈이 정확히 맞음.
//   ConditionVariable(THa): 생산·소비 핑퐁 N 번이 정확히 맞고 알림이 늘 닿음, notifyAll 한 번이 waitFor(10초)로 기다리는 K 개를 곧바로 다 깨움,
//          waitFor 시간 다 됨 → false(ms 이상 걸림), 신호 받음 → true, 깨어난 뒤 잠금을 쥐고 있음(다른 스레드 tryLock false).
//   Debug 판(NDEBUG 없음, build.bat debug): 재진입 → 알림 하나·교착 없음·안쪽 unlock 뒤에도 바깥이 쥔 채, 남의 unlock → 알림·풀리지 않음,
//          재진입 tryLock → 알림·false, wait·waitFor 를 거친 바른 쓰임에는 알림 없음, 기다린 뒤 주인 기록이 되살아남.
//   UnlockGuard(2026-11-30): 범위 동안 다른 스레드가 잡을 수 있음, 범위가 끝나면 다시 쥠(다른 스레드 tryLock false), 경합 셈이 맞음.
//   LockGuard(m, ADOPT_LOCK): tryLock 으로 잡은 것을 넘겨받아 범위 끝에서 한 번만 풂(대역으로 lock 0·unlock 1, 실제 Mutex 는 풀린 뒤 잡힘).

#include "yr_mutex.h"
#ifndef NDEBUG
#   include "yr_log.h"
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <type_traits>

using namespace yr;

// ---------------------------------------------------------------- 시험 틀

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static_assert(!std::is_copy_constructible<Mutex>::value && !std::is_copy_assignable<Mutex>::value, "Mutex 복사 없음");
static_assert(!std::is_move_constructible<Mutex>::value && !std::is_move_assignable<Mutex>::value, "Mutex 이동 없음");
static_assert(!std::is_copy_constructible<LockGuard<Mutex>>::value, "LockGuard 복사 없음");
static_assert(!std::is_copy_constructible<RecursiveMutex>::value && !std::is_move_constructible<RecursiveMutex>::value, "RecursiveMutex 복사·이동 없음");
static_assert(!std::is_copy_constructible<ConditionVariable>::value && !std::is_move_constructible<ConditionVariable>::value, "ConditionVariable 복사·이동 없음");
static_assert(!std::is_copy_constructible<UnlockGuard<Mutex>>::value, "UnlockGuard 복사 없음");

// ---------------------------------------------------------------- LockGuard 대역

struct FakeMutex {
    int locks = 0;
    int unlocks = 0;
    void lock() { ++locks; }
    void unlock() { ++unlocks; }
};

static void testGuardFake() {
    FakeMutex f;
    {
        LockGuard g(f);   // M 추론
        CHECK(f.locks == 1 && f.unlocks == 0);
        {
            LockGuard<FakeMutex> g2(f);
            CHECK(f.locks == 2 && f.unlocks == 0);
        }
        CHECK(f.locks == 2 && f.unlocks == 1);
    }
    CHECK(f.locks == 2 && f.unlocks == 2);
}

// ---------------------------------------------------------------- 경합

static void testContention() {
    static const int THREADS = 8;
    static const int ITERS = 50000;
    Mutex m;
    int64_t counter = 0;   // 원자 아님 — 잠금이 지킴
    std::atomic<int> inside{ 0 };
    std::atomic<int> overlap{ 0 };
    std::atomic<bool> go{ false };
    std::thread th[THREADS];
    for (int t = 0; t < THREADS; ++t) {
        th[t] = std::thread([&] {
            while (!go.load(std::memory_order_acquire)) { std::this_thread::yield(); }
            for (int i = 0; i < ITERS; ++i) {
                LockGuard g(m);
                if (inside.fetch_add(1, std::memory_order_relaxed) != 0) { overlap.fetch_add(1, std::memory_order_relaxed); }
                // 읽고·쉬고·쓰기(잠금이 없으면 쉽게 잃어버리는 꼴)
                const int64_t v = counter;
                if ((i & 255) == 0) { std::this_thread::yield(); }
                counter = v + 1;
                inside.fetch_sub(1, std::memory_order_relaxed);
            }
        });
    }
    go.store(true, std::memory_order_release);
    for (int t = 0; t < THREADS; ++t) { th[t].join(); }
    CHECK(counter == int64_t(THREADS) * ITERS);
    CHECK(overlap.load() == 0);
}

// ---------------------------------------------------------------- tryLock

static void testTryLock() {
    Mutex m;
    // 비어 있으면 잡힘(다른 스레드에서 확인한 뒤 놓음)
    CHECK(m.tryLock());
    // 쥔 동안 다른 스레드의 tryLock 은 false — std::mutex 는 같은 스레드 재진입이 정의되지 않으므로 다른 스레드에서 봄
    bool otherGot = true;
    std::thread a([&] { otherGot = m.tryLock(); if (otherGot) { m.unlock(); } });
    a.join();
    CHECK(!otherGot);
    m.unlock();
    bool otherGot2 = false;
    std::thread b([&] { otherGot2 = m.tryLock(); if (otherGot2) { m.unlock(); } });
    b.join();
    CHECK(otherGot2);
    // lock 으로 쥔 것도 같음
    m.lock();
    bool otherGot3 = true;
    std::thread c([&] { otherGot3 = m.tryLock(); if (otherGot3) { m.unlock(); } });
    c.join();
    CHECK(!otherGot3);
    m.unlock();
    {
        LockGuard g(m);
        bool otherGot4 = true;
        std::thread d([&] { otherGot4 = m.tryLock(); if (otherGot4) { m.unlock(); } });
        d.join();
        CHECK(!otherGot4);
    }
    CHECK(m.tryLock());   // LockGuard 가 놓았음
    m.unlock();

    // tryLock 만으로 도는 셈: 잡은 횟수만큼 정확히 올라감
    static const int THREADS = 4;
    static const int SUCCESSES = 20000;
    int64_t counter = 0;
    std::atomic<int64_t> failures{ 0 };
    std::thread th[THREADS];
    for (int t = 0; t < THREADS; ++t) {
        th[t] = std::thread([&] {
            int got = 0;
            while (got < SUCCESSES) {
                if (m.tryLock()) {
                    ++counter;
                    m.unlock();
                    ++got;
                }
                else { failures.fetch_add(1, std::memory_order_relaxed); }
            }
        });
    }
    for (int t = 0; t < THREADS; ++t) { th[t].join(); }
    CHECK(counter == int64_t(THREADS) * SUCCESSES);
    std::printf("  tryLock spin: %lld failed tries\n", static_cast<long long>(failures.load()));
}

// 여러 Mutex 를 만들고 지우기(저장소 안의 std::mutex 생성·소멸 — ASan 이 넘침을 봄)
static void testMany() {
    Mutex* ms = new Mutex[64];
    for (int i = 0; i < 64; ++i) {
        ms[i].lock();
        ms[i].unlock();
        CHECK(ms[i].tryLock());
        ms[i].unlock();
    }
    delete[] ms;
}

// ---------------------------------------------------------------- RecursiveMutex

static void testRecursive() {
    RecursiveMutex m;
    m.lock();
    CHECK(m.tryLock());   // 두 겹
    {
        LockGuard g(m);   // 세 겹
        bool other = true;
        std::thread a([&] { other = m.tryLock(); if (other) { m.unlock(); } });
        a.join();
        CHECK(!other);
    }
    m.unlock();   // 한 겹 남음
    bool other2 = true;
    std::thread b([&] { other2 = m.tryLock(); if (other2) { m.unlock(); } });
    b.join();
    CHECK(!other2);
    m.unlock();   // 다 풂
    bool other3 = false;
    std::thread c([&] { other3 = m.tryLock(); if (other3) { m.unlock(); } });
    c.join();
    CHECK(other3);

    // 겹쳐 잡는 경합: 바깥·안쪽 두 겹 아래에서 원자 아닌 셈
    static const int THREADS = 6;
    static const int ITERS = 20000;
    int64_t counter = 0;
    std::atomic<int> inside{ 0 };
    std::atomic<int> overlap{ 0 };
    std::thread th[THREADS];
    for (int t = 0; t < THREADS; ++t) {
        th[t] = std::thread([&] {
            for (int i = 0; i < ITERS; ++i) {
                LockGuard outer(m);
                if (inside.fetch_add(1, std::memory_order_relaxed) != 0) { overlap.fetch_add(1, std::memory_order_relaxed); }
                {
                    LockGuard inner(m);
                    const int64_t v = counter;
                    if ((i & 255) == 0) { std::this_thread::yield(); }
                    counter = v + 1;
                }
                inside.fetch_sub(1, std::memory_order_relaxed);
            }
        });
    }
    for (int t = 0; t < THREADS; ++t) { th[t].join(); }
    CHECK(counter == int64_t(THREADS) * ITERS);
    CHECK(overlap.load() == 0);
}

// ---------------------------------------------------------------- ConditionVariable

// 핑퐁: 두 스레드가 차례(turn)를 넘기며 원자 아닌 셈을 올림. 차례를 어기면 셈이 틀림.
// 기다림은 waitFor(100ms) 고리 — 깨우기가 고장 나도 끝나기는 함(돌연변이 시험이 멈추지 않게).
static void testPingPong() {
    static const int ROUNDS = 20000;
    Mutex m;
    ConditionVariable cv;
    int turn = 0;          // 0: ping 차례, 1: pong 차례 — m 이 지킴
    int64_t counter = 0;   // m 이 지킴
    int badTurn = 0;
    std::atomic<int> timeouts{ 0 };
    std::thread pong([&] {
        for (int i = 0; i < ROUNDS; ++i) {
            LockGuard g(m);
            while (turn != 1) { if (!cv.waitFor(g, 100)) { timeouts.fetch_add(1); } }
            if (counter != 2 * int64_t(i) + 1) { ++badTurn; }
            ++counter;
            turn = 0;
            cv.notifyOne();
        }
    });
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < ROUNDS; ++i) {
        LockGuard g(m);
        while (turn != 0) { if (!cv.waitFor(g, 100)) { timeouts.fetch_add(1); } }
        if (counter != 2 * int64_t(i)) { ++badTurn; }
        ++counter;
        turn = 1;
        cv.notifyOne();
    }
    pong.join();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(counter == 2 * int64_t(ROUNDS));
    CHECK(badTurn == 0);
    CHECK(timeouts.load() == 0);   // 알림이 늘 닿음(100ms 넘게 걸린 차례가 없음)
    std::printf("  ping-pong: %d rounds in %.1f ms\n", ROUNDS, ms);
}

// notifyAll: K 개가 waitFor(10초)로 같은 문을 기다리다 한 번의 notifyAll 로 다 깨어남(notifyOne 이면 나머지는 10초를 다 채움).
static void testNotifyAll() {
    static const int K = 6;
    Mutex m;
    ConditionVariable cv;      // 문
    ConditionVariable ready;   // "기다리기 시작" 알림
    bool open = false;
    int waiting = 0;
    int woke = 0;
    std::thread th[K];
    for (int t = 0; t < K; ++t) {
        th[t] = std::thread([&] {
            LockGuard g(m);
            ++waiting;
            ready.notifyOne();
            while (!open) {
                if (!cv.waitFor(g, 10000)) { break; }   // 시간 다 됨이면 문이 닫힌 채 나감 — woke 안 셈
            }
            if (open) { ++woke; }
        });
    }
    {
        // waiting == K 를 잠금 아래에서 보면 K 개가 모두 cv.waitFor 안에 있음(올린 뒤 잠금을 놓는 곳이 거기뿐)
        LockGuard g(m);
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (waiting != K && std::chrono::steady_clock::now() < until) { ready.waitFor(g, 100); }
        CHECK(waiting == K);
        open = true;
        cv.notifyAll();
    }
    const auto t0 = std::chrono::steady_clock::now();
    for (int t = 0; t < K; ++t) { th[t].join(); }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(woke == K);
    CHECK(ms < 2000.0);
    std::printf("  notifyAll: %d woke in %.2f ms\n", woke, ms);
}

static void testWaitFor() {
    Mutex m;
    ConditionVariable cv;
    // 아무도 알리지 않음 → false, ms 이상 걸림(가짜 깨움이면 다시 기다림)
    {
        LockGuard g(m);
        const auto t0 = std::chrono::steady_clock::now();
        bool got = true;
        int spurious = 0;
        while (got && spurious < 1000) {
            got = cv.waitFor(g, 50);
            if (got) { ++spurious; }
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        CHECK(!got);
        CHECK(ms >= 49.0);
        // 돌아온 뒤 잠금을 쥐고 있음
        bool other = true;
        std::thread a([&] { other = m.tryLock(); if (other) { m.unlock(); } });
        a.join();
        CHECK(!other);
        std::printf("  waitFor(50) timeout: %.1f ms, %d spurious\n", ms, spurious);
    }
    // 다른 스레드가 알림 → true, 깨어난 뒤 잠금을 쥐고 있음
    {
        bool flag = false;
        bool got = false;
        std::thread a([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            LockGuard g(m);
            flag = true;
            cv.notifyOne();
        });
        {
            LockGuard g(m);
            int tries = 0;
            while (!flag && tries < 3) { got = cv.waitFor(g, 5000); ++tries; }
            CHECK(flag);
            CHECK(got);
            bool other = true;
            std::thread b([&] { other = m.tryLock(); if (other) { m.unlock(); } });
            b.join();
            CHECK(!other);
        }
        a.join();
    }
}

#ifndef NDEBUG
// ---------------------------------------------------------------- Debug 검사

static void testDebugChecks() {
    Mutex m;
    const uint32_t c0 = debugAlertCount();
    // 재진입: 알림 하나, 교착 없음, 안쪽 unlock 뒤에도 바깥이 쥔 채
    m.lock();
    m.lock();
    CHECK(debugAlertCount() == c0 + 1);
    m.unlock();
    bool other = true;
    std::thread a([&] { other = m.tryLock(); if (other) { m.unlock(); } });
    a.join();
    CHECK(!other);
    // 재진입 tryLock: 알림·false
    CHECK(!m.tryLock());
    CHECK(debugAlertCount() == c0 + 2);
    // 남의 unlock: 알림·풀리지 않음
    std::thread b([&] { m.unlock(); });
    b.join();
    CHECK(debugAlertCount() == c0 + 3);
    bool other2 = true;
    std::thread c([&] { other2 = m.tryLock(); if (other2) { m.unlock(); } });
    c.join();
    CHECK(!other2);
    m.unlock();
    CHECK(debugAlertCount() == c0 + 3);
    CHECK(m.tryLock());
    m.unlock();

    // wait·waitFor 를 거친 바른 쓰임: 알림 없음(기다리는 동안 다른 스레드가 같은 잠금을 잡고 풂, 돌아와 이 스레드가 풂)
    ConditionVariable cv;
    int posted = 0;
    int taken = 0;
    std::thread d([&] {
        for (int i = 0; i < 4; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            LockGuard g(m);
            ++posted;
            cv.notifyAll();
        }
    });
    for (int i = 0; i < 4; ++i) {
        LockGuard g(m);
        int tries = 0;
        while (posted == taken && tries < 50) {
            if (i & 1) { cv.waitFor(g, 100); } else { cv.wait(g); }
            ++tries;
        }
        ++taken;
    }
    d.join();
    {
        LockGuard g(m);
        cv.waitFor(g, 1);
    }
    CHECK(taken == 4);
    CHECK(debugAlertCount() == c0 + 3);
    // 기다린 뒤 주인 기록이 되살아남: 남의 unlock 이 다시 알림
    {
        LockGuard g(m);
        cv.waitFor(g, 1);
        std::thread e([&] { m.unlock(); });
        e.join();
        CHECK(debugAlertCount() == c0 + 4);
    }
    CHECK(debugAlertCount() == c0 + 4);
    CHECK(m.tryLock());
    m.unlock();
}
#endif

// ---------------------------------------------------------------- UnlockGuard · ADOPT_LOCK

static void testUnlockGuard() {
    Mutex m;
    {
        LockGuard g(m);
        {
            UnlockGuard u(g);
            bool other = false;   // 풀린 동안 다른 스레드가 잡음
            std::thread a([&] { other = m.tryLock(); if (other) { m.unlock(); } });
            a.join();
            CHECK(other);
        }
        bool other2 = true;       // 다시 쥠
        std::thread b([&] { other2 = m.tryLock(); if (other2) { m.unlock(); } });
        b.join();
        CHECK(!other2);
    }
    CHECK(m.tryLock());
    m.unlock();

    // 일을 잠금 밖에서: 각 스레드가 잠근 채 셈을 올리고, 잠금 밖(UnlockGuard)에서 쉼 — 잠금 안 겹침 없음, 셈 정확
    static const int THREADS = 4;
    static const int ITERS = 20000;
    int64_t counter = 0;
    std::atomic<int> inside{ 0 };
    std::atomic<int> overlap{ 0 };
    std::atomic<int> outside{ 0 };
    std::thread th[THREADS];
    for (int t = 0; t < THREADS; ++t) {
        th[t] = std::thread([&] {
            LockGuard g(m);
            for (int i = 0; i < ITERS; ++i) {
                if (inside.fetch_add(1, std::memory_order_relaxed) != 0) { overlap.fetch_add(1, std::memory_order_relaxed); }
                const int64_t v = counter;
                counter = v + 1;
                inside.fetch_sub(1, std::memory_order_relaxed);
                if ((i & 63) == 0) {
                    UnlockGuard u(g);
                    outside.fetch_add(1, std::memory_order_relaxed);
                    std::this_thread::yield();
                }
            }
        });
    }
    for (int t = 0; t < THREADS; ++t) { th[t].join(); }
    CHECK(counter == int64_t(THREADS) * ITERS);
    CHECK(overlap.load() == 0);
    CHECK(outside.load() == THREADS * ((ITERS + 63) / 64));
}

static void testAdopt() {
    FakeMutex f;
    {
        LockGuard<FakeMutex> g(f, ADOPT_LOCK);
        CHECK(f.locks == 0 && f.unlocks == 0);
    }
    CHECK(f.locks == 0 && f.unlocks == 1);

    Mutex m;
    CHECK(m.tryLock());
    {
        LockGuard g(m, ADOPT_LOCK);
        bool other = true;
        std::thread a([&] { other = m.tryLock(); if (other) { m.unlock(); } });
        a.join();
        CHECK(!other);
    }
    bool other2 = false;   // 범위 끝에서 풀림
    std::thread b([&] { other2 = m.tryLock(); if (other2) { m.unlock(); } });
    b.join();
    CHECK(other2);
}

int main() {
    testGuardFake();
    testContention();
    testTryLock();
    testMany();
    testRecursive();
    testPingPong();
    testNotifyAll();
    testWaitFor();
    testUnlockGuard();
    testAdopt();
#ifndef NDEBUG
    testDebugChecks();
    std::printf("(debug checks on) ");
#endif
    std::printf("mutex: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
