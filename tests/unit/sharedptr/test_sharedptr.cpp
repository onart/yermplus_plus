// SharedPtr 다형(spec-20 R) CPU 단위 시험과 마이크로 벤치. tests/unit/sharedptr/build.bat 이 MSVC(또는 NDK clang)로 직접 빌드합니다.
//   check: 세 배치(인라인 블록·머리 헤더·포인터 든 블록)의 크기, 복사·이동·놓기, 약한 참조·lock, 업·다운캐스트(단일 사슬·다중 상속·가상 상속),
//          실제 타입 소멸자(기반 소멸자가 가상이 아니어도), 과정렬(alignas 64), MT 경합(스레드 여럿 복사/놓기·lock 과 마지막 놓기).
//          판 2 에서 주소가 어긋나는 캐스트는 알림(YR_DEBUG_ALERT) + 빈 핸들 — 알림은 Windows 에서 벡터 예외 처리기가 세고 넘깁니다.
//   bench: 복사+놓기·get·lock 을 판마다(Release). SP_OLD 로 빌드하면 main 의 옛 헤더로 인라인 판만 잽니다(견줄 기준).
// 컴파일 실패여야 하는 것(배치가 다른 캐스트 등)은 compile_fail.cpp 가 따로 봅니다.
// 돌연변이 시험은 YR_MUT 갈래를 넣은 헤더 사본으로 같은 시험을 돌립니다(build.bat mut).

#include "yr_shared_ptr.h"

#if defined(_WIN32)
#   define NOMINMAX
#   include <Windows.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

using namespace yr;

// ---------------------------------------------------------------- 시험 틀

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static volatile long g_alerts = 0;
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
// ARM(NDK clang)의 알림은 __builtin_trap(돌아오지 않음)이라 세고 넘길 수 없습니다 — 알림 시험은 Windows 에서만 돕니다.
#define EXPECT_ALERTS(n, ...) do { const long before_ = g_alerts; __VA_ARGS__; CHECK(g_alerts - before_ == (n)); } while (0)

// 살아 있는 시험 객체 수(모든 타입 합). 각 시험 끝에 0 이어야 합니다.
static std::atomic<int> g_live{ 0 };

// ---------------------------------------------------------------- 시험 타입

// 판 1: 비다형, 표시 없음.
struct Plain {
    int x;
    explicit Plain(int v) : x(v) { ++g_live; }
    ~Plain() { --g_live; }
};

#ifndef SP_OLD
// 판 2: 다형 단일 사슬.
struct PolyBase {
    int a = 1;
    PolyBase() { ++g_live; }
    virtual ~PolyBase() { --g_live; }
    virtual int id() const { return 1; }
};
struct PolyMid : PolyBase {
    int b = 2;
    int id() const override { return 2; }
};
static int g_leafDtor = 0;
struct PolyLeaf : PolyMid {
    int c = 3;
    ~PolyLeaf() override { ++g_leafDtor; }
    int id() const override { return 3; }
};
struct PolyOther : PolyBase {
    int id() const override { return 9; }
};

// 판 2: 비다형 opt-in(기반 소멸자가 가상이 아님 — 지우개가 실제 타입 소멸자를 불러야 함).
struct CastBase {
    int a = 4;
    CastBase() { ++g_live; }
    ~CastBase() { --g_live; }
};
static int g_castDerDtor = 0;
struct CastDer : CastBase {
    int b = 5;
    ~CastDer() { ++g_castDerDtor; }
};
template<> struct yr::SharedPtrCastable<CastBase> : std::true_type {};
template<> struct yr::SharedPtrCastable<CastDer> : std::true_type {};

// 판 2: 다중 상속(둘째 기반은 주소가 다름 → 알림), 가상 상속(가상 기반 주소가 다름 → 알림).
struct MA { int a = 10; MA() { ++g_live; } virtual ~MA() { --g_live; } };
struct MB { int b = 20; virtual ~MB() {} virtual int bid() const { return 20; } };
struct MAB : MA, MB { int c = 30; int bid() const override { return 21; } };
struct VHRoot { int r = 40; VHRoot() { ++g_live; } virtual ~VHRoot() { --g_live; } };
struct VH : virtual VHRoot { int h = 41; };

// 판 3: 다중 상속.
struct OA { int a = 50; OA() { ++g_live; } virtual ~OA() { --g_live; } virtual int aid() const { return 50; } };
struct OB { int b = 60; virtual ~OB() {} virtual int bid() const { return 60; } };
static int g_oabDtor = 0;
struct OAB : OA, OB { int c = 70; ~OAB() override { ++g_oabDtor; } int bid() const override { return 61; } };
template<> struct yr::SharedPtrBlockLayout<OA> : std::true_type {};
template<> struct yr::SharedPtrBlockLayout<OB> : std::true_type {};
template<> struct yr::SharedPtrBlockLayout<OAB> : std::true_type {};
struct OOther : OB { int o = 62; };
template<> struct yr::SharedPtrBlockLayout<OOther> : std::true_type {};

// 판 3: 가상 상속(다이아몬드).
struct VRoot { int r = 80; VRoot() { ++g_live; } virtual ~VRoot() { --g_live; } virtual int vid() const { return 80; } };
struct VL : virtual VRoot { int l = 81; };
struct VR : virtual VRoot { int rr = 82; };
struct VDiamond : VL, VR { int d = 83; int vid() const override { return 83; } };
template<> struct yr::SharedPtrBlockLayout<VRoot> : std::true_type {};
template<> struct yr::SharedPtrBlockLayout<VL> : std::true_type {};
template<> struct yr::SharedPtrBlockLayout<VR> : std::true_type {};
template<> struct yr::SharedPtrBlockLayout<VDiamond> : std::true_type {};

// 판 3: 비다형도 표시하면 판 3.
struct OPlain { int v; explicit OPlain(int x) : v(x) { ++g_live; } ~OPlain() { --g_live; } };
template<> struct yr::SharedPtrBlockLayout<OPlain> : std::true_type {};

// 과정렬.
struct alignas(64) AlignedPoly : PolyBase { char pad[3] = {}; int id() const override { return 64; } };
struct alignas(64) AlignedOuter : OA { char pad[5] = {}; };
template<> struct yr::SharedPtrBlockLayout<AlignedOuter> : std::true_type {};

// 불완전 타입을 멤버로 드는 자리(yr_audio.h 의 SharedPtr<detail::SoundData> 꼴). 판 3 표시는 불완전해도 특수화로 봄.
struct LaterPlain;
struct LaterOuter;
template<> struct yr::SharedPtrBlockLayout<LaterOuter> : std::true_type {};
struct HoldsIncomplete {
    SharedPtr<LaterPlain> p;
    SharedPtr<LaterOuter> q;
};
struct LaterPlain { int x = 90; LaterPlain() { ++g_live; } ~LaterPlain() { --g_live; } };
struct LaterOuter { int y = 91; LaterOuter() { ++g_live; } virtual ~LaterOuter() { --g_live; } };

// 핸들 크기: 판 1·2 한 낱말, 판 3 두 낱말(약한 참조도).
static_assert(sizeof(SharedPtr<Plain>) == sizeof(void*));
static_assert(sizeof(SharedPtr<Plain, true>) == sizeof(void*));
static_assert(sizeof(SharedPtrMT<Plain, true>) == sizeof(void*));
static_assert(sizeof(SharedPtr<PolyBase>) == sizeof(void*));
static_assert(sizeof(SharedPtrMT<PolyBase, true>) == sizeof(void*));
static_assert(sizeof(SharedPtr<CastBase>) == sizeof(void*));
static_assert(sizeof(SharedPtr<OA>) == 2 * sizeof(void*));
static_assert(sizeof(SharedPtrMT<OA, true>) == 2 * sizeof(void*));
static_assert(sizeof(WeakPtr<Plain>) == sizeof(void*));
static_assert(sizeof(WeakPtr<PolyBase>) == sizeof(void*));
static_assert(sizeof(WeakPtrMT<PolyBase>) == sizeof(void*));
static_assert(sizeof(WeakPtr<OA>) == 2 * sizeof(void*));
static_assert(sizeof(WeakPtrMT<OA>) == 2 * sizeof(void*));
static_assert(sizeof(HoldsIncomplete) == 3 * sizeof(void*));
static_assert(detail::sharedLayoutOf<Plain> == detail::SharedLayout::INLINE);
static_assert(detail::sharedLayoutOf<PolyBase> == detail::SharedLayout::HEADER);
static_assert(detail::sharedLayoutOf<CastBase> == detail::SharedLayout::HEADER);
static_assert(detail::sharedLayoutOf<OA> == detail::SharedLayout::OUTER);
static_assert(detail::sharedLayoutOf<OPlain> == detail::SharedLayout::OUTER);
// 변환이 되는 것·안 되는 것(오버로드 고르기에 끼지 않음)
static_assert(std::is_convertible_v<SharedPtr<PolyLeaf>, SharedPtr<PolyBase>>);
static_assert(!std::is_convertible_v<SharedPtr<PolyBase>, SharedPtr<PolyLeaf>>);
static_assert(!std::is_convertible_v<SharedPtr<PolyLeaf>, SharedPtr<OA>>);
static_assert(!std::is_convertible_v<SharedPtrMT<PolyLeaf>, SharedPtr<PolyBase>>);
static_assert(!std::is_convertible_v<SharedPtr<PolyLeaf, true>, SharedPtr<PolyBase>>);
#endif

// ---------------------------------------------------------------- 판마다 같은 시험

// 만들기·복사·이동·놓기·useCount. make 는 새 대상을, value 는 그 대상의 읽을 값을.
template<class P, class Make, class Value>
static void basicCycle(Make make, Value value, int expect) {
    const int live0 = g_live.load();
    {
        P a = make();
        CHECK(a && a.useCount() == 1 && value(a) == expect);
        CHECK(g_live.load() == live0 + 1);
        P b = a;
        CHECK(a.useCount() == 2 && b.get() == a.get());
        P c = std::move(b);
        CHECK(!b && b.get() == nullptr && c.useCount() == 2);
        b = c;
        CHECK(c.useCount() == 3);
        P& same = b;
        b = same;   // 자기 대입
        CHECK(c.useCount() == 3);
        c.reset();
        CHECK(!c && a.useCount() == 2);
        P d;
        CHECK(!d && d.get() == nullptr && d.useCount() == 0);
        d = std::move(a);
        CHECK(!a && d.useCount() == 2 && value(d) == expect);
        a = P();
        b.reset();
        CHECK(d.useCount() == 1 && g_live.load() == live0 + 1);
    }
    CHECK(g_live.load() == live0);
}

// 약한 참조: 만들기·복사·lock·expired, 마지막 강한 놓기 뒤 lock 은 빈 핸들. W 는 WeakPtr 또는 WeakPtrMT.
template<class P, class W, class Make, class Value>
static void weakCycle(Make make, Value value, int expect) {
    const int live0 = g_live.load();
    W w;
    CHECK(w.expired() && !w.lock());
    {
        P a = make();
        w = W(a);
        W w2 = w;
        CHECK(!w.expired() && !w2.expired());
        P l = w2.lock();
        CHECK(l && l.get() == a.get() && a.useCount() == 2 && value(l) == expect);
        l.reset();
        W w3(a);   // 둘째 약한 참조는 같은 앵커
        CHECK(!w3.expired());
    }
    CHECK(g_live.load() == live0);
    CHECK(w.expired() && !w.lock());
}

static void testInline() {
    auto make = [] { return makeShared<Plain>(7); };
    auto value = [](const auto& p) { return p->x; };
    basicCycle<SharedPtr<Plain>>(make, value, 7);
    basicCycle<SharedPtrMT<Plain>>([] { return makeSharedMT<Plain>(8); }, value, 8);
    weakCycle<SharedPtr<Plain, true>, WeakPtr<Plain>>([] { return makeShared<Plain, true>(9); }, value, 9);
    weakCycle<SharedPtrMT<Plain, true>, WeakPtrMT<Plain>>([] { return makeSharedMT<Plain, true>(10); }, value, 10);
}

#ifndef SP_OLD
static void testHeader() {
    auto id = [](const auto& p) { return p->id(); };
    basicCycle<SharedPtr<PolyBase>>([] { return SharedPtr<PolyBase>(makeShared<PolyLeaf>()); }, id, 3);
    basicCycle<SharedPtrMT<PolyBase>>([] { return SharedPtrMT<PolyBase>(makeSharedMT<PolyMid>()); }, id, 2);
    basicCycle<SharedPtr<PolyLeaf>>([] { return makeShared<PolyLeaf>(); }, id, 3);
    weakCycle<SharedPtr<PolyBase, true>, WeakPtr<PolyBase>>([] { return SharedPtr<PolyBase, true>(makeShared<PolyLeaf, true>()); }, id, 3);
    weakCycle<SharedPtrMT<PolyBase, true>, WeakPtrMT<PolyBase>>([] { return SharedPtrMT<PolyBase, true>(makeSharedMT<PolyLeaf, true>()); }, id, 3);
    weakCycle<SharedPtr<CastBase, true>, WeakPtr<CastBase>>([] { return SharedPtr<CastBase, true>(makeShared<CastDer, true>()); },
                                                          [](const auto& p) { return p->a; }, 4);

    // 업캐스트: 사슬 따라, 카운터는 하나, 주소는 완전 객체 주소 그대로.
    {
        const int dtor0 = g_leafDtor;
        SharedPtr<PolyLeaf> leaf = makeShared<PolyLeaf>();
        SharedPtr<PolyMid> mid = leaf;
        SharedPtr<PolyBase> base = mid;
        CHECK(leaf.useCount() == 3 && base->id() == 3 && static_cast<void*>(base.get()) == static_cast<void*>(leaf.get()));
        SharedPtr<PolyBase> moved = std::move(mid);   // 변환 이동: 카운터 그대로
        CHECK(!mid && leaf.useCount() == 3);
        base = leaf;   // 변환 대입
        CHECK(leaf.useCount() == 3);
        // 다운캐스트
        SharedPtr<PolyLeaf> back = sharedDowncast<PolyLeaf>(base);
        CHECK(back.get() == leaf.get() && leaf.useCount() == 4);
        SharedPtr<PolyMid> backMid = sharedDowncast<PolyMid>(base);
        CHECK(backMid && backMid->b == 2 && leaf.useCount() == 5);
        SharedPtr<PolyOther> wrong;
        EXPECT_ALERTS(0, wrong = sharedDowncast<PolyOther>(base));   // 틀린 타입은 알림 없이 빈 핸들
        CHECK(!wrong && leaf.useCount() == 5);
        SharedPtr<PolyBase> none;
        CHECK(!sharedDowncast<PolyLeaf>(none));
        SharedPtr<PolyBase> fromNone = SharedPtr<PolyLeaf>();
        CHECK(!fromNone);
        leaf.reset(); base.reset(); moved.reset(); back.reset();
        CHECK(g_leafDtor == dtor0 && backMid.useCount() == 1);
        backMid.reset();
        CHECK(g_leafDtor == dtor0 + 1);
    }
    // 비다형 opt-in: 기반 소멸자가 가상이 아니어도 지우개가 CastDer 소멸자를 부름.
    {
        const int dtor0 = g_castDerDtor;
        SharedPtr<CastBase> b = makeShared<CastDer>();
        CHECK(b->a == 4 && static_cast<CastDer*>(b.get())->b == 5);
        b.reset();
        CHECK(g_castDerDtor == dtor0 + 1);
    }
    // 다중 상속: 첫째 기반(주소 같음)은 되고, 둘째 기반은 알림 + 빈 핸들(원본 몫은 그대로).
    {
        SharedPtr<MAB> ab = makeShared<MAB>();
        SharedPtr<MA> a = ab;
        CHECK(a && ab.useCount() == 2);
        SharedPtr<MAB> back = sharedDowncast<MAB>(a);
        CHECK(back.get() == ab.get() && ab.useCount() == 3);
#if defined(_WIN32) && !defined(NDEBUG)
        SharedPtr<MB> b;
        EXPECT_ALERTS(1, b = ab);
        CHECK(!b && ab.useCount() == 3);
        EXPECT_ALERTS(1, b = SharedPtr<MAB>(ab));   // 오른값도
        CHECK(!b && ab.useCount() == 3);
#endif
    }
    // 가상 상속: 가상 기반은 주소가 다름 → 알림 + 빈 핸들.
#if defined(_WIN32) && !defined(NDEBUG)
    {
        SharedPtr<VH> h = makeShared<VH>();
        SharedPtr<VHRoot> r;
        EXPECT_ALERTS(1, r = h);
        CHECK(!r && h.useCount() == 1);
    }
#endif
    // 과정렬
    {
        std::vector<SharedPtr<PolyBase>> v;
        for (int i = 0; i < 16; ++i) {
            v.push_back(makeShared<AlignedPoly>());
            CHECK(reinterpret_cast<uintptr_t>(v.back().get()) % 64 == 0 && v.back()->id() == 64);
        }
        SharedPtr<AlignedPoly> back = sharedDowncast<AlignedPoly>(v[3]);
        CHECK(back && back->pad[0] == 0);
        WeakPtr<PolyBase> w;
        SharedPtr<PolyBase, true> aw = makeShared<AlignedPoly, true>();
        w = WeakPtr<PolyBase>(aw);
        CHECK(w.lock().get() == aw.get());
    }
    CHECK(g_live.load() == 0);
}

static void testOuter() {
    auto bid = [](const auto& p) { return p->bid(); };
    basicCycle<SharedPtr<OB>>([] { return SharedPtr<OB>(makeShared<OAB>()); }, bid, 61);
    basicCycle<SharedPtrMT<OB>>([] { return SharedPtrMT<OB>(makeSharedMT<OAB>()); }, bid, 61);
    basicCycle<SharedPtr<OPlain>>([] { return makeShared<OPlain>(5); }, [](const auto& p) { return p->v; }, 5);
    weakCycle<SharedPtr<OB, true>, WeakPtr<OB>>([] { return SharedPtr<OB, true>(makeShared<OAB, true>()); }, bid, 61);
    weakCycle<SharedPtrMT<OB, true>, WeakPtrMT<OB>>([] { return SharedPtrMT<OB, true>(makeSharedMT<OAB, true>()); }, bid, 61);
    weakCycle<SharedPtr<VRoot, true>, WeakPtr<VRoot>>([] { return SharedPtr<VRoot, true>(makeShared<VDiamond, true>()); },
                                                    [](const auto& p) { return p->vid(); }, 83);

    // 다중 상속: 둘 다 되고 주소는 각 기반의 것, 지우기는 한 번(OAB 소멸자).
    {
        const int dtor0 = g_oabDtor;
        SharedPtr<OAB> ab = makeShared<OAB>();
        SharedPtr<OA> a = ab;
        SharedPtr<OB> b = ab;
        CHECK(ab.useCount() == 3 && a->a == 50 && b->b == 60 && b->bid() == 61);
        CHECK(static_cast<void*>(b.get()) == static_cast<void*>(static_cast<OB*>(ab.get())) && static_cast<void*>(b.get()) != static_cast<void*>(ab.get()));
        SharedPtr<OAB> back = sharedDowncast<OAB>(b);
        CHECK(back.get() == ab.get() && ab.useCount() == 4);
        SharedPtr<OOther> wrong = sharedDowncast<OOther>(b);
        CHECK(!wrong && wrong.get() == nullptr && ab.useCount() == 4);
        SharedPtr<OB> moved = std::move(back);
        CHECK(!back && moved.get() == b.get() && ab.useCount() == 4);
        ab.reset(); a.reset(); b.reset();
        CHECK(g_oabDtor == dtor0 && moved.useCount() == 1);
        moved.reset();
        CHECK(g_oabDtor == dtor0 + 1);
    }
    // 가상 상속(다이아몬드): 양쪽·가상 기반, 다운캐스트 가로질러.
    {
        SharedPtr<VDiamond> d = makeShared<VDiamond>();
        SharedPtr<VL> l = d;
        SharedPtr<VR> r = d;
        SharedPtr<VRoot> root = l;
        CHECK(d.useCount() == 4 && root->r == 80 && root->vid() == 83 && l->l == 81 && r->rr == 82);
        CHECK(static_cast<VRoot*>(d.get()) == root.get());
        SharedPtr<VDiamond> back = sharedDowncast<VDiamond>(root);
        CHECK(back.get() == d.get());
        SharedPtr<VR> side = sharedDowncast<VR>(root);
        CHECK(side.get() == r.get() && d.useCount() == 6);
        // 약한 참조는 변환된 기반 주소를 그대로 돌려줌
        SharedPtr<VR, true> rw = makeShared<VDiamond, true>();
        WeakPtr<VR> w(rw);
        SharedPtr<VR, true> locked = w.lock();
        CHECK(locked.get() == rw.get() && locked->rr == 82);
    }
    // 과정렬
    {
        std::vector<SharedPtr<OA>> v;
        for (int i = 0; i < 16; ++i) {
            v.push_back(makeShared<AlignedOuter>());
            CHECK(reinterpret_cast<uintptr_t>(v.back().get()) % 64 == 0 && v.back()->a == 50);
        }
    }
    // 불완전 타입으로 멤버를 두었던 자리
    {
        HoldsIncomplete h;
        h.p = makeShared<LaterPlain>();
        h.q = makeShared<LaterOuter>();
        HoldsIncomplete h2 = h;
        CHECK(h.p.useCount() == 2 && h2.q->y == 91 && h.q.useCount() == 2);
    }
    CHECK(g_live.load() == 0);
}
#endif

// ---------------------------------------------------------------- MT 경합

// 스레드 여럿이 같은 대상을 복사·놓기, 그동안 약한 참조 lock 과 마지막 놓기가 겹침. 끝에 산 객체 0.
template<class P, class W, class Make>
static void mtStress(Make make, int rounds) {
    const int threads = 8;
    for (int round = 0; round < rounds; ++round) {
        P owner = make();
        W weak(owner);
        std::atomic<int> started{ 0 };
        std::atomic<int> locked{ 0 };
        std::vector<std::thread> ts;
        for (int t = 0; t < threads; ++t) {
            ts.emplace_back([&, t] {
                P mine = owner;   // 시작 전 몫
                ++started;
                while (started.load() < threads) {}
                for (int i = 0; i < 2000; ++i) {
                    P c = mine;
                    P d = std::move(c);
                    if (t & 1) {
                        P l = weak.lock();
                        if (l) { ++locked; }
                    }
                }
                mine.reset();
                // 주인이 놓인 뒤에도 lock 이 빈 핸들로 끝나야 함(되살리지 않음)
                for (int i = 0; i < 2000; ++i) {
                    P l = weak.lock();
                    if (l) { ++locked; }
                }
            });
        }
        while (started.load() < threads) {}
        owner.reset();
        for (auto& th : ts) { th.join(); }
        CHECK(weak.expired() && !weak.lock());
    }
    CHECK(g_live.load() == 0);
}

static void testMT() {
    mtStress<SharedPtrMT<Plain, true>, WeakPtrMT<Plain>>([] { return makeSharedMT<Plain, true>(1); }, 50);
#ifndef SP_OLD
    mtStress<SharedPtrMT<PolyBase, true>, WeakPtrMT<PolyBase>>([] { return SharedPtrMT<PolyBase, true>(makeSharedMT<PolyLeaf, true>()); }, 50);
    mtStress<SharedPtrMT<OB, true>, WeakPtrMT<OB>>([] { return SharedPtrMT<OB, true>(makeSharedMT<OAB, true>()); }, 50);
#endif
}

// ---------------------------------------------------------------- 벤치

static volatile uintptr_t g_sink = 0;

// 복사+놓기(같은 대상 하나를 N 번), get(핸들 배열을 훑어 값 읽기), lock(약한 참조에서 강한 참조 만들고 놓기).
template<class P, class W, class Make, class Read>
static void benchOne(const char* name, Make make, Read read) {
    using clock = std::chrono::steady_clock;
    const int N = 20000000;
    P p = make();
    auto t0 = clock::now();
    for (int i = 0; i < N; ++i) {
        P c = p;
        g_sink = g_sink + reinterpret_cast<uintptr_t>(c.get());
    }
    auto t1 = clock::now();
    const int M = 4096;
    std::vector<P> arr;
    arr.reserve(M);
    for (int i = 0; i < M; ++i) { arr.push_back(make()); }
    const int R = 5000;
    auto t2 = clock::now();
    uintptr_t s = 0;
    for (int r = 0; r < R; ++r) {
        for (int i = 0; i < M; ++i) { s += static_cast<uintptr_t>(read(arr[i])); }
    }
    g_sink = g_sink + s;
    auto t3 = clock::now();
    W w(p);
    auto t4 = clock::now();
    for (int i = 0; i < N; ++i) {
        P l = w.lock();
        g_sink = g_sink + reinterpret_cast<uintptr_t>(l.get());
    }
    auto t5 = clock::now();
    auto ns = [](clock::duration d, double n) { return std::chrono::duration<double, std::nano>(d).count() / n; };
    std::printf("%-34s copy+release %6.2f ns  get %6.3f ns  lock+release %6.2f ns\n", name,
                ns(t1 - t0, N), ns(t3 - t2, double(M) * R), ns(t5 - t4, N));
}

static void bench() {
    auto x = [](const auto& p) { return p->x; };
    benchOne<SharedPtr<Plain, true>, WeakPtr<Plain>>("inline     SharedPtr<Plain,true>", [] { return makeShared<Plain, true>(1); }, x);
    benchOne<SharedPtrMT<Plain, true>, WeakPtrMT<Plain>>("inline     SharedPtrMT<Plain,true>", [] { return makeSharedMT<Plain, true>(1); }, x);
#ifndef SP_OLD
    auto a = [](const auto& p) { return p->a; };
    benchOne<SharedPtr<PolyBase, true>, WeakPtr<PolyBase>>("header     SharedPtr<PolyBase,true>", [] { return SharedPtr<PolyBase, true>(makeShared<PolyLeaf, true>()); }, a);
    benchOne<SharedPtrMT<PolyBase, true>, WeakPtrMT<PolyBase>>("header     SharedPtrMT<PolyBase,true>", [] { return SharedPtrMT<PolyBase, true>(makeSharedMT<PolyLeaf, true>()); }, a);
    auto b = [](const auto& p) { return p->b; };
    benchOne<SharedPtr<OB, true>, WeakPtr<OB>>("outer      SharedPtr<OB,true>", [] { return SharedPtr<OB, true>(makeShared<OAB, true>()); }, b);
    benchOne<SharedPtrMT<OB, true>, WeakPtrMT<OB>>("outer      SharedPtrMT<OB,true>", [] { return SharedPtrMT<OB, true>(makeSharedMT<OAB, true>()); }, b);
#endif
}

int main(int argc, char** argv) {
#if defined(_WIN32)
    AddVectoredExceptionHandler(1, onBreak);
#endif
    if (argc > 1 && std::strcmp(argv[1], "bench") == 0) {
        bench();
        return 0;
    }
    testInline();
#ifndef SP_OLD
    testHeader();
    testOuter();
#endif
    testMT();
    CHECK(g_live.load() == 0);
    std::printf("sharedptr: %d checks, %d failed, %ld alerts\n", g_checks, g_failed, static_cast<long>(g_alerts));
    return g_failed ? 1 : 0;
}
