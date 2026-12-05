// yr_published.h·cpp(spec-36 게시 포인터, 노드 PUBLISHED) CPU 단위 시험. tests/unit/published/build.bat 이 MSVC 로 직접 빌드합니다.
//   한 스레드: 게시 전 nullptr, 게시 뒤 그 판, 다음 게시 뒤에도 옛 판 주소·내용이 살아 있음, reset·소멸자가 모든 판을 지움(살아 있는 수 0),
//              reset 뒤 다시 게시할 수 있음, release() 로 넘기는 소유자를 받음.
//   스트레스: 쓰는 스레드 하나가 판 N 개를 차례로 게시(판 안의 값들이 서로 맞게 — 합이 판 번호에서 정해짐), 읽는 스레드 여럿이 동시에
//              load 해 판 안의 값이 맞는지(찢긴 판 없음)·판 번호가 줄지 않는지(한 스레드 안에서 단조) 확인.

#include "yr_published.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <type_traits>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static_assert(!std::is_copy_constructible<Published<int>>::value && !std::is_move_constructible<Published<int>>::value, "Published 복사·이동 없음");

// release() 로 넘기는 최소 소유자(시험이 소유 헤더에 기대지 않게)
template<class T>
struct Owner {
    T* p;
    explicit Owner(T* q) : p(q) {}
    Owner(Owner&& o) noexcept : p(o.p) { o.p = nullptr; }
    ~Owner() { delete p; }
    T* release() { T* q = p; p = nullptr; return q; }
};

static std::atomic<int> g_live{ 0 };
struct Version {
    static const int N = 64;
    uint64_t number;
    uint64_t values[N];
    explicit Version(uint64_t n) : number(n) {
        for (int i = 0; i < N; ++i) { values[i] = n * 1000003u + uint64_t(i); }
        g_live.fetch_add(1);
    }
    ~Version() { g_live.fetch_sub(1); }
    bool consistent() const {
        for (int i = 0; i < N; ++i) { if (values[i] != number * 1000003u + uint64_t(i)) { return false; } }
        return true;
    }
};

static void testSingle() {
    g_live = 0;
    {
        Published<Version> p;
        CHECK(p.load() == nullptr);
        p.publish(Owner<Version>(new Version(1)));
        const Version* v1 = p.load();
        CHECK(v1 && v1->number == 1 && v1->consistent());
        p.publish(Owner<Version>(new Version(2)));
        const Version* v2 = p.load();
        CHECK(v2 && v2 != v1 && v2->number == 2);
        CHECK(v1->number == 1 && v1->consistent());   // 옛 판이 살아 있음
        CHECK(g_live.load() == 2);
        p.reset();
        CHECK(p.load() == nullptr);
        CHECK(g_live.load() == 0);
        p.publish(Owner<Version>(new Version(3)));
        CHECK(p.load() && p.load()->number == 3);
        p.publish(Owner<Version>(new Version(4)));
        CHECK(g_live.load() == 2);
    }
    CHECK(g_live.load() == 0);   // 소멸자가 사슬을 다 지움
}

static void testStress() {
    static const int READERS = 6;
    static const uint64_t VERSIONS = 20000;
    g_live = 0;
    {
        Published<Version> p;
        p.publish(Owner<Version>(new Version(0)));
        std::atomic<bool> done{ false };
        std::atomic<int64_t> torn{ 0 };
        std::atomic<int64_t> backwards{ 0 };
        std::atomic<int64_t> reads{ 0 };
        std::thread th[READERS];
        for (int r = 0; r < READERS; ++r) {
            th[r] = std::thread([&] {
                uint64_t last = 0;
                int64_t n = 0;
                while (!done.load(std::memory_order_relaxed)) {
                    const Version* v = p.load();
                    if (!v->consistent()) { torn.fetch_add(1); }
                    if (v->number < last) { backwards.fetch_add(1); }
                    last = v->number;
                    ++n;
                }
                reads.fetch_add(n);
            });
        }
        for (uint64_t i = 1; i <= VERSIONS; ++i) {
            p.publish(Owner<Version>(new Version(i)));
            if ((i & 63) == 0) { std::this_thread::yield(); }
        }
        done = true;
        for (int r = 0; r < READERS; ++r) { th[r].join(); }
        CHECK(torn.load() == 0);
        CHECK(backwards.load() == 0);
        CHECK(p.load()->number == VERSIONS);
        CHECK(g_live.load() == int(VERSIONS) + 1);
        std::printf("  stress: %d readers, %llu versions, %lld reads\n", READERS, static_cast<unsigned long long>(VERSIONS), static_cast<long long>(reads.load()));
    }
    CHECK(g_live.load() == 0);
}

int main() {
    testSingle();
    testStress();
    std::printf("published: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
