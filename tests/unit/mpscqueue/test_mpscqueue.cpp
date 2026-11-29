// yr_mpsc_queue.h·cpp(spec-36 THb, 노드 MPSC_QUEUE) CPU 단위 시험. tests/unit/mpscqueue/build.bat 이 MSVC 로 직접 빌드합니다.
//   한 스레드: 넣은 순서 그대로, 빈 out 에 꺼내기·차 있는 out 뒤에 붙이기, empty, 두 번째 꺼내기는 빈 것.
//   이동만 되는 T: 꺼낸 것은 out 이 가짐, 꺼내지 않은 것은 큐 소멸자가 지움(살아 있는 수 셈 0).
//   스트레스: 생산자 P(1·2·4·8) × N 을 소비자 하나가 되풀이해 꺼냄 — 잃음·겹침 없음, 생산자마다 순번이 1 씩 오름(생산자별 FIFO).
//            out 을 비워 두는 판(바꿔치기 길)과 남겨 두는 판(뒤에 붙이기 길) 둘 다.
//   측정(release 판, YR_MPSC_NO_BENCH 면 뺌): 생산자 수마다 항목당 ns, 1000 개 꺼내기 한 번의 비용.

#include "yr_mpsc_queue.h"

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

static_assert(!std::is_copy_constructible<MpscQueue<int>>::value && !std::is_move_constructible<MpscQueue<int>>::value, "MpscQueue 복사·이동 없음");

// ---------------------------------------------------------------- 한 스레드

template<class Q>
static void testBasic(const char* name) {
    Q q;
    CHECK(q.empty());
    for (int i = 1; i <= 5; ++i) { q.push(int(i)); }
    CHECK(!q.empty());
    Array<int> out;
    q.drain(&out);
    CHECK(q.empty());
    CHECK(out.size() == 5);
    bool order = out.size() == 5;
    for (size_t i = 0; i < out.size(); ++i) { if (out[i] != int(i) + 1) { order = false; } }
    CHECK(order);
    q.drain(&out);   // 빈 큐 — 그대로
    CHECK(out.size() == 5);
    // 차 있는 out 뒤에 붙이기
    Array<int> keep;
    keep.pushBack(9);
    q.push(10);
    q.push(11);
    q.drain(&keep);
    CHECK(keep.size() == 3 && keep[0] == 9 && keep[1] == 10 && keep[2] == 11);
    // 꺼낸 뒤 다시 넣기(바꿔치기로 받은 용량을 큐가 씀)
    out.clear();
    for (int i = 0; i < 100; ++i) { q.push(int(i)); }
    q.drain(&out);
    bool order2 = out.size() == 100;
    for (size_t i = 0; i < out.size(); ++i) { if (out[i] != int(i)) { order2 = false; } }
    CHECK(order2);
    std::printf("  %s basic\n", name);
}

static int g_live = 0;
struct MoveOnly {
    int* v;
    explicit MoveOnly(int x) : v(new int(x)) { ++g_live; }
    MoveOnly(MoveOnly&& o) noexcept : v(o.v) { o.v = nullptr; ++g_live; }
    MoveOnly(const MoveOnly&) = delete;
    MoveOnly& operator=(const MoveOnly&) = delete;
    MoveOnly& operator=(MoveOnly&&) = delete;
    ~MoveOnly() { delete v; --g_live; }
};

template<template<class> class Q>
static void testMoveOnly(const char* name) {
    g_live = 0;
    {
        Q<MoveOnly> q;
        for (int i = 0; i < 3; ++i) { q.push(MoveOnly(i)); }
        Array<MoveOnly> out;
        q.drain(&out);
        CHECK(out.size() == 3 && out[0].v && *out[0].v == 0 && *out[2].v == 2);
        CHECK(g_live == 3);
        for (int i = 0; i < 4; ++i) { q.push(MoveOnly(i)); }   // 꺼내지 않음 — 소멸자가 지움
        CHECK(g_live == 7);
    }
    CHECK(g_live == 0);
    std::printf("  %s move-only\n", name);
}

// ---------------------------------------------------------------- 스트레스

template<class Q>
static void testStress(const char* name, int producers, int perProducer, bool keepOut) {
    Q q;
    std::atomic<bool> go{ false };
    std::thread* th = new std::thread[producers];
    for (int p = 0; p < producers; ++p) {
        th[p] = std::thread([&q, &go, p, perProducer] {
            while (!go.load(std::memory_order_acquire)) { std::this_thread::yield(); }
            for (int i = 0; i < perProducer; ++i) { q.push((uint64_t(p) << 32) | uint64_t(i)); }
        });
    }
    int64_t* next = new int64_t[producers];
    for (int p = 0; p < producers; ++p) { next[p] = 0; }
    const int64_t total = int64_t(producers) * perProducer;
    int64_t got = 0;
    int64_t bad = 0;
    int64_t drains = 0;
    Array<uint64_t> out;
    size_t seen = 0;   // keepOut: out 안에서 이미 본 앞쪽
    go.store(true, std::memory_order_release);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (got < total && std::chrono::steady_clock::now() < until) {
        if (!keepOut) { out.clear(); seen = 0; }
        q.drain(&out);
        ++drains;
        for (size_t i = seen; i < out.size(); ++i) {
            const int p = int(out[i] >> 32);
            const int64_t s = int64_t(out[i] & 0xFFFFFFFFu);
            if (p < 0 || p >= producers || s != next[p]) { ++bad; }
            if (p >= 0 && p < producers) { next[p] = s + 1; }
            ++got;
        }
        seen = out.size();
        if (keepOut && out.size() > 4096) { out.clear(); seen = 0; }
    }
    for (int p = 0; p < producers; ++p) { th[p].join(); }
    Array<uint64_t> rest;
    q.drain(&rest);
    CHECK(got == total);
    CHECK(bad == 0);
    CHECK(rest.empty());
    CHECK(q.empty());
    bool all = true;
    for (int p = 0; p < producers; ++p) { if (next[p] != perProducer) { all = false; } }
    CHECK(all);
    std::printf("  %s stress P=%d N=%d %s: %lld drains\n", name, producers, perProducer, keepOut ? "append" : "swap", static_cast<long long>(drains));
    delete[] next;
    delete[] th;
}

// ---------------------------------------------------------------- 측정

template<class Q>
static double benchThroughput(int producers, int total) {
    Q q;
    std::atomic<bool> go{ false };
    const int per = total / producers;
    std::thread* th = new std::thread[producers];
    for (int p = 0; p < producers; ++p) {
        th[p] = std::thread([&q, &go, per] {
            while (!go.load(std::memory_order_acquire)) { std::this_thread::yield(); }
            for (int i = 0; i < per; ++i) { q.push(uint64_t(i)); }
        });
    }
    Array<uint64_t> out;
    int64_t got = 0;
    const int64_t want = int64_t(per) * producers;
    const auto t0 = std::chrono::steady_clock::now();
    go.store(true, std::memory_order_release);
    while (got < want) {
        out.clear();
        q.drain(&out);
        got += int64_t(out.size());
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
    for (int p = 0; p < producers; ++p) { th[p].join(); }
    delete[] th;
    return ns / double(want);
}

template<class Q>
static double benchDrain(int items, int reps) {
    Q q;
    Array<uint64_t> out;
    double ns = 0;
    for (int r = 0; r < reps; ++r) {
        for (int i = 0; i < items; ++i) { q.push(uint64_t(i)); }
        out.clear();
        const auto t0 = std::chrono::steady_clock::now();
        q.drain(&out);
        ns += std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
    }
    return ns / reps;
}

#ifdef NDEBUG
static void bench() {
    static const int TOTAL = 2000000;
    std::printf("  bench (ns/item, best of 3, %d items):\n", TOTAL);
    std::printf("    producers   MpscQueue\n");
    const int ps[] = { 1, 2, 4, 8 };
    for (int p : ps) {
        double a = 1e30;
        for (int k = 0; k < 3; ++k) {
            const double x = benchThroughput<MpscQueue<uint64_t>>(p, TOTAL);
            if (x < a) { a = x; }
        }
        std::printf("    %9d   %9.1f\n", p, a);
    }
    std::printf("    drain 1000 (us): MpscQueue %.2f\n", benchDrain<MpscQueue<uint64_t>>(1000, 200) / 1000.0);
}
#endif

int main() {
    testBasic<MpscQueue<int>>("MpscQueue");
    testMoveOnly<MpscQueue>("MpscQueue");
    const int ps[] = { 1, 2, 4, 8 };
    const int n = std::getenv("YR_MPSC_SMALL") ? 2000 : 50000;
    for (int p : ps) {
        testStress<MpscQueue<uint64_t>>("MpscQueue", p, n, false);
    }
    testStress<MpscQueue<uint64_t>>("MpscQueue", 4, n, true);
#ifdef NDEBUG
    if (!std::getenv("YR_MPSC_NO_BENCH")) { bench(); }
#endif
    std::printf("mpscqueue: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
