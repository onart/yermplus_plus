// Function<Sig>(FUNCTION 노드, yr_function.h) CPU 단위 시험. tests/unit/function/build.bat 이 MSVC 로 직접 빌드합니다.
//   빈 상태(기본·nullptr·빈 함수 포인터), 작은 붙잡이(객체 안)·큰 붙잡이(힙 하나)·정렬이 큰 것·이동이 noexcept 아닌 것(힙),
//   복사·이동·대입·swap·nullptr 대입, 붙잡은 객체의 생성·소멸 수(새는 것·두 번 소멸 없음), 반환값과 인자 전달(값·참조·이동만 되는 인자).
// 힙을 쓰는지는 전역 operator new 를 바꿔 세어 봅니다.

#include "yr_function.h"
#include "yr_unique_ptr.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <malloc.h>   // _aligned_malloc(Windows 빌드만)
#include <new>
#include <type_traits>
#include <utility>

using namespace yr;

// ---------------------------------------------------------------- 시험 틀

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---------------------------------------------------------------- 할당 셈

static long g_news = 0;
static long g_deletes = 0;
void* operator new(size_t n) {
    ++g_news;
    void* p = std::malloc(n ? n : 1);
    if (!p) { std::abort(); }
    return p;
}
void operator delete(void* p) noexcept {
    if (p) { ++g_deletes; }
    std::free(p);
}
void operator delete(void* p, size_t) noexcept {
    if (p) { ++g_deletes; }
    std::free(p);
}
// 정렬이 큰 것(alignas(32) 등)은 C++17 정렬 판으로 옴
void* operator new(size_t n, std::align_val_t a) {
    ++g_news;
    void* p = _aligned_malloc(n ? n : 1, size_t(a));
    if (!p) { std::abort(); }
    return p;
}
void operator delete(void* p, std::align_val_t) noexcept {
    if (p) { ++g_deletes; }
    _aligned_free(p);
}
void operator delete(void* p, size_t, std::align_val_t) noexcept {
    if (p) { ++g_deletes; }
    _aligned_free(p);
}
void* operator new[](size_t n) { return operator new(n); }
void operator delete[](void* p) noexcept { operator delete(p); }
void operator delete[](void* p, size_t) noexcept { operator delete(p); }

// ---------------------------------------------------------------- 셈 타입

struct Counts {
    int made = 0;
    int copied = 0;
    int moved = 0;
    int dead = 0;
    int live() const { return made + copied + moved - dead; }
};
static Counts g_c;
static void resetCounts() { g_c = Counts{}; }

struct Tracked {
    int v = 0;
    Tracked() { ++g_c.made; }
    explicit Tracked(int x) : v(x) { ++g_c.made; }
    Tracked(const Tracked& o) : v(o.v) { ++g_c.copied; }
    Tracked(Tracked&& o) noexcept : v(o.v) { o.v = -1; ++g_c.moved; }
    Tracked& operator=(const Tracked& o) { v = o.v; return *this; }
    Tracked& operator=(Tracked&& o) noexcept { v = o.v; o.v = -1; return *this; }
    ~Tracked() { ++g_c.dead; }
};

// 이동이 noexcept 가 아닌 것(작아도 힙에).
struct ThrowyMove {
    Tracked t;
    explicit ThrowyMove(int x) : t(x) {}
    ThrowyMove(const ThrowyMove&) = default;
    ThrowyMove(ThrowyMove&& o) noexcept(false) : t(static_cast<Tracked&&>(o.t)) {}
    int operator()(int a) const { return t.v + a; }
};

// 정렬이 포인터보다 큰 것(힙에).
struct alignas(32) Aligned {
    Tracked t;
    explicit Aligned(int x) : t(x) {}
    int operator()(int a) const {
        // 힙에서도 정렬을 지켰는지
        const bool ok = (reinterpret_cast<uintptr_t>(this) % 32) == 0;
        return ok ? t.v + a : -999;
    }
};

static int freeAdd(int a, int b) { return a + b; }
static int freeMul(int a, int b) { return a * b; }

using IntFn = Function<int(int)>;
static_assert(sizeof(IntFn) == 5 * sizeof(void*));   // 버퍼 넷 + 연산 표 하나
static_assert(std::is_nothrow_move_constructible_v<IntFn>);
static_assert(std::is_nothrow_move_assignable_v<IntFn>);
static_assert(std::is_copy_constructible_v<IntFn>);
static_assert(std::is_constructible_v<IntFn, int (*)(int)>);
static_assert(!std::is_constructible_v<IntFn, int (*)(int, int)>);   // 시그니처가 다르면 막힘
static_assert(!std::is_constructible_v<IntFn, int>);
static_assert(std::is_constructible_v<Function<void(int)>, int (*)(int)>);   // void 반환은 결과를 버림
static_assert(std::is_constructible_v<Function<long(int)>, int (*)(int)>);   // 반환 변환
// 멤버 포인터는 받지 않음(invocable 이어도 — f(args...) 로 부르므로 받으면 C2064, 2026-11-18 이 시험이 찾음)
struct MemberHost {
    int v;
    int get() const { return v; }
};
static_assert(std::is_invocable_r_v<int, int (MemberHost::*)() const, const MemberHost&>);
static_assert(!std::is_constructible_v<Function<int(const MemberHost&)>, int (MemberHost::*)() const>);
static_assert(!std::is_constructible_v<Function<int(const MemberHost&)>, int MemberHost::*>);
static_assert(!std::is_assignable_v<Function<int(const MemberHost&)>&, int (MemberHost::*)() const>);

// ---------------------------------------------------------------- 시험

static void testEmpty() {
    IntFn a;
    CHECK(!a && a == nullptr && !(a != nullptr));
    IntFn b(nullptr);
    CHECK(!b);
    int (*nullFp)(int) = nullptr;
    IntFn c(nullFp);   // 빈 함수 포인터 → 빈 Function
    CHECK(!c);
    IntFn d(a);
    CHECK(!d);
    IntFn e(std::move(a));
    CHECK(!e && !a);
    e = nullptr;
    CHECK(!e);
    Function<int(int, int)> fp(&freeAdd);
    CHECK(static_cast<bool>(fp) && fp(2, 3) == 5);
    fp = &freeMul;
    CHECK(fp(2, 3) == 6);
    int (*nullFp2)(int, int) = nullptr;
    fp = nullFp2;
    CHECK(!fp);
}

static void testSmallCapture() {
    resetCounts();
    const long n0 = g_news;
    {
        Tracked t(10);
        IntFn f = [t](int a) { return t.v + a; };   // Tracked 하나 = 객체 안
        CHECK(g_news == n0);
        CHECK(f(5) == 15);
        CHECK(g_c.copied == 1);

        // 복사: 붙잡은 것 복사, 할당 없음
        IntFn g(f);
        CHECK(g(1) == 11 && g_c.copied == 2 && g_news == n0);
        // 이동: 붙잡은 것 이동 + 원래 껍데기 소멸, 원래 것은 빔
        const int deadBefore = g_c.dead;
        IntFn h(std::move(f));
        CHECK(!f && h(2) == 12);
        CHECK(g_c.moved >= 1 && g_c.dead == deadBefore + 1);
        CHECK(g_news == n0);
        // 대입
        IntFn k;
        k = g;
        CHECK(k(0) == 10);
        k = std::move(h);
        CHECK(!h && k(0) == 10);
        const IntFn& sk = k;
        k = sk;   // 자기 복사 대입
        CHECK(k(0) == 10);
        IntFn& mk = k;
        k = std::move(mk);   // 자기 이동 대입
        CHECK(static_cast<bool>(k) && k(0) == 10);
        CHECK(g_news == n0);
        // 다른 람다를 대입하면 옛 붙잡이 소멸
        const int liveBefore = g_c.live();
        k = [](int a) { return -a; };
        CHECK(g_c.live() == liveBefore - 1 && k(3) == -3);
        g = nullptr;
        CHECK(!g && g_c.live() == liveBefore - 2);
    }
    CHECK(g_c.live() == 0);
    CHECK(g_news == n0);

    // 상태가 바뀌는 붙잡이(mutable) — 호출마다 같은 객체
    {
        int calls = 0;
        IntFn counter = [n = 0, &calls](int a) mutable { ++calls; return n += a; };
        CHECK(counter(1) == 1 && counter(2) == 3 && counter(3) == 6 && calls == 3);
        IntFn copy(counter);   // 복사는 상태도 복사
        CHECK(copy(10) == 16 && counter(1) == 7);
    }
}

static void testLargeCapture() {
    resetCounts();
    const long n0 = g_news;
    const long d0 = g_deletes;
    {
        Tracked t(7);
        char pad[64] = {};
        pad[63] = 1;
        IntFn f = [t, pad](int a) { return t.v + a + pad[63]; };   // 큼 → 힙 하나
        CHECK(g_news == n0 + 1);
        CHECK(f(2) == 10);

        // 이동: 포인터만 옮김(할당·붙잡이 이동 없음)
        const int movedBefore = g_c.moved;
        IntFn g(std::move(f));
        CHECK(!f && g(0) == 8);
        CHECK(g_news == n0 + 1 && g_c.moved == movedBefore);

        // 복사: 새 힙 하나
        IntFn h(g);
        CHECK(g_news == n0 + 2 && h(0) == 8);
        // 대입으로 덮으면 옛 힙 해제
        h = [](int a) { return a; };
        CHECK(g_deletes == d0 + 1 && h(4) == 4);
        // swap(큰 것 ↔ 작은 것)
        g.swap(h);
        CHECK(g(4) == 4 && h(0) == 8);
        CHECK(g_news == n0 + 2);
    }
    CHECK(g_c.live() == 0);
    CHECK(g_news - n0 == g_deletes - d0);

    // 이동이 noexcept 가 아님·정렬이 큼 → 작아도 힙
    resetCounts();
    const long n1 = g_news;
    const long d1 = g_deletes;
    {
        IntFn a = ThrowyMove(3);
        CHECK(g_news == n1 + 1 && a(1) == 4);
        IntFn b = Aligned(5);
        CHECK(g_news == n1 + 2 && b(1) == 6);
        IntFn c(b);
        CHECK(g_news == n1 + 3 && c(2) == 7);
        IntFn d(std::move(a));
        CHECK(g_news == n1 + 3 && d(0) == 3 && !a);
    }
    CHECK(g_c.live() == 0);
    CHECK(g_news - n1 == g_deletes - d1);
}

// 인자 전달과 반환값
static void testArgsAndReturn() {
    // 참조 인자는 참조로
    {
        Function<void(int&)> inc = [](int& x) { ++x; };
        int v = 1;
        inc(v);
        inc(v);
        CHECK(v == 3);
        Function<const int&(const int&)> id = [](const int& x) -> const int& { return x; };
        CHECK(&id(v) == &v);
    }
    // 값 인자: rvalue 는 이동만(복사 없음)
    resetCounts();
    {
        Function<int(Tracked)> take = [](Tracked t) { return t.v; };
        CHECK(take(Tracked(4)) == 4);
        CHECK(g_c.copied == 0);
        Tracked l(5);
        CHECK(take(l) == 5);
        CHECK(g_c.copied == 1);   // lvalue 는 operator() 의 매개변수로 한 번 복사, 안으로는 이동
        Function<int(Tracked&&)> takeRef = [](Tracked&& t) { Tracked m(static_cast<Tracked&&>(t)); return m.v; };
        const int movedBefore = g_c.moved;
        CHECK(takeRef(Tracked(6)) == 6);
        CHECK(g_c.copied == 1 && g_c.moved == movedBefore + 1);
    }
    CHECK(g_c.live() == 0);
    // 이동만 되는 인자
    {
        Function<int(UniquePtr<int>)> own = [](UniquePtr<int> p) { return *p; };
        CHECK(own(makeUnique<int>(42)) == 42);
    }
    // 반환값: 값으로(복사 없이)
    resetCounts();
    {
        Function<Tracked(int)> make = [](int x) { return Tracked(x); };
        Tracked r = make(8);
        CHECK(r.v == 8 && g_c.copied == 0);
        Function<UniquePtr<int>()> mk = [] { return makeUnique<int>(9); };
        UniquePtr<int> p = mk();
        CHECK(p != nullptr && *p == 9);
        // void 반환에 값 돌려주는 것을 담으면 결과를 버림
        int side = 0;
        Function<void(int)> drop = [&side](int x) { side = x; return x * 2; };
        drop(5);
        CHECK(side == 5);
        // 반환 변환
        Function<long long(int)> widen = [](int x) { return x; };
        CHECK(widen(-3) == -3LL);
        // 여러 인자
        Function<int(int, int, int)> sum3 = [](int a, int b, int c) { return a * 100 + b * 10 + c; };
        CHECK(sum3(1, 2, 3) == 123);
    }
    CHECK(g_c.live() == 0);
    // const Function 도 부를 수 있음(상태 바꾸는 붙잡이도 — std::function 과 같음)
    {
        int n = 0;
        const Function<void()> bump = [&n] { ++n; };
        bump();
        bump();
        CHECK(n == 2);
    }
    // 함수 객체(멤버 operator())
    {
        struct Adder {
            int k;
            int operator()(int a) const { return a + k; }
        };
        IntFn f = Adder{ 100 };
        CHECK(f(1) == 101);
    }
}

// 붙잡은 객체의 소멸 수(작은 것·큰 것·복사·이동·대입을 섞어도 정확히 한 번씩)
static void testDestructorCounts() {
    resetCounts();
    const long n0 = g_news;
    const long d0 = g_deletes;
    {
        Tracked small(1);
        Tracked big(2);
        char pad[48] = {};
        IntFn fs = [small](int) { return small.v; };
        IntFn fb = [big, pad](int) { return big.v + pad[0]; };
        IntFn arr[4];
        arr[0] = fs;
        arr[1] = fb;
        arr[2] = std::move(fs);
        arr[3] = std::move(fb);
        arr[0].swap(arr[3]);
        CHECK(arr[0](0) == 2 && arr[1](0) == 2 && arr[2](0) == 1 && arr[3](0) == 1);
        arr[1] = arr[2];
        CHECK(arr[1](0) == 1);
        IntFn tmp(std::move(arr[0]));
        arr[0] = std::move(tmp);
        CHECK(arr[0](0) == 2 && !tmp);
    }
    CHECK(g_c.live() == 0);
    CHECK(g_news - n0 == g_deletes - d0);
}

int main() {
    testEmpty();
    testSmallCapture();
    testLargeCapture();
    testArgsAndReturn();
    testDestructorCounts();
    std::printf("function: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
