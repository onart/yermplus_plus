// yr_mutex.h·yr_mutex.cpp(spec-24 SD, 노드 MUTEX) CPU 단위 시험. tests/unit/mutex/build.bat 이 MSVC 로 직접 빌드합니다.
//   Mutex: 복사·이동 없음(static_assert). 스레드 여럿이 LockGuard 아래에서 같은 셈(원자 아님)을 올림 → 끝 값이 정확히 맞음,
//          잠근 안에 동시에 들어온 스레드가 하나뿐(들어온 수를 원자로 셈).
//   tryLock: 다른 스레드가 쥐고 있으면 false(기다리지 않음), 놓은 뒤엔 true. tryLock 만으로 도는 셈도 정확히 맞음.
//   LockGuard<M>: 아무것도 안 하는 대역 M 으로 lock·unlock 이 범위 시작·끝에 한 번씩 불림, 템플릿 인수 추론(LockGuard g(m);).

#include "yr_mutex.h"

#include <atomic>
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

int main() {
    testGuardFake();
    testContention();
    testTryLock();
    testMany();
    std::printf("mutex: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
