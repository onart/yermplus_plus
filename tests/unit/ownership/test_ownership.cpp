// 소유 꼴(OWNERSHIP 노드) CPU 단위 시험. tests/unit/ownership/build.bat 이 MSVC 로 직접 빌드합니다.
//   Unique<Derived, T>(yr_unique.h): 값 핸들의 해제·이동·reset·release(RELEASABLE).
//   UniquePtr<U>·UniquePtr<U[]>(yr_unique_ptr.h): nullptr·이동·reset(p)·swap·== nullptr·파생 → 기반 이동·배열·makeUnique.
//   detail::DeepCopy(yr_deep_copy.h): 시험용 본체 + DeepCopyArray — 복사가 깊은 복사, 이동은 옮김.
//   detail::Cow(yr_cow.h): 시험용 본체 + CowArray — 쓰기 전까지 공유, 쓰면 떼어 냄, 참조 수·해제.
// 셈 타입(Tracked)이 생성·복사·이동·소멸을 세어 새는 것·두 번 해제가 없는지 봅니다(시험마다 살아 있는 수 0).
// SharedPtr 는 tests/unit/sharedptr 가 봅니다.

#include "yr_unique_ptr.h"
#include "yr_deep_copy.h"
#include "yr_cow.h"
#include "yr_array.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <type_traits>
#include <utility>

using namespace yr;

// ---------------------------------------------------------------- 시험 틀

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---------------------------------------------------------------- 셈 타입

struct Counts {
    int made = 0;    // 기본·값 생성
    int copied = 0;
    int moved = 0;
    int dead = 0;    // 소멸(옮겨진 껍데기 포함)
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

// 파생 → 기반(기반 소멸자 가상).
static int g_baseDtor = 0;
static int g_derDtor = 0;
struct Animal {
    Tracked t;
    Animal() : t(1) {}
    virtual ~Animal() { ++g_baseDtor; }
    virtual int legs() const { return 0; }
};
struct Dog : Animal {
    Tracked u;
    Dog() : u(2) {}
    ~Dog() override { ++g_derDtor; }
    int legs() const override { return 4; }
};

// ---------------------------------------------------------------- Unique<Derived, T>

static int g_disposed = 0;
static int g_lastDisposed = 0;
// 정수 핸들(빈 값 -1). release() 는 닫혀 있음.
struct Handle : Unique<Handle, int> {
    using Unique::Unique;
    static constexpr int NONE = -1;
    friend Unique;
private:
    void disposeValue() { ++g_disposed; g_lastDisposed = get(); }
};
// release() 를 연 판.
struct RelHandle : Unique<RelHandle, int> {
    using Unique::Unique;
    static constexpr int NONE = 0;
    static constexpr bool RELEASABLE = true;
    void disposeValue() { ++g_disposed; g_lastDisposed = get(); }
};

static_assert(!std::is_copy_constructible_v<Handle>);
static_assert(!std::is_copy_assignable_v<Handle>);
static_assert(std::is_nothrow_move_constructible_v<Handle>);
static_assert(std::is_nothrow_move_assignable_v<Handle>);
static_assert(sizeof(Handle) == sizeof(int));

static void testUnique() {
    g_disposed = 0;
    {
        Handle a;
        CHECK(!a);
        CHECK(a.get() == -1);
        a.reset();   // 빈 것 reset 은 아무것도 안 함
        CHECK(g_disposed == 0);
    }
    CHECK(g_disposed == 0);
    {
        Handle a(7);
        CHECK(static_cast<bool>(a));
        CHECK(a.get() == 7);
        Handle b(std::move(a));
        CHECK(!a);
        CHECK(b.get() == 7);
        CHECK(g_disposed == 0);
        Handle c(3);
        c = std::move(b);   // 옛 3 을 해제하고 7 을 받음
        CHECK(g_disposed == 1 && g_lastDisposed == 3);
        CHECK(!b && c.get() == 7);
        Handle& same = c;
        c = std::move(same);   // 자기 이동 대입은 아무것도 안 함
        CHECK(g_disposed == 1 && c.get() == 7);
        c.reset();
        CHECK(g_disposed == 2 && g_lastDisposed == 7);
        CHECK(!c);
        c.reset();
        CHECK(g_disposed == 2);
        Handle d(0);   // 0 은 빈 값이 아님
        CHECK(static_cast<bool>(d));
    }
    CHECK(g_disposed == 3 && g_lastDisposed == 0);
    {
        RelHandle r(5);
        const int v = r.release();
        CHECK(v == 5);
        CHECK(!r);
        CHECK(g_disposed == 3);
        RelHandle z(0);   // 빈 값으로 만든 것은 비어 있음
        CHECK(!z);
    }
    CHECK(g_disposed == 3);
}

// ---------------------------------------------------------------- UniquePtr

static_assert(sizeof(UniquePtr<Tracked>) == sizeof(void*));
static_assert(sizeof(UniquePtr<Tracked[]>) == sizeof(void*));
static_assert(!std::is_copy_constructible_v<UniquePtr<Tracked>>);
static_assert(!std::is_copy_assignable_v<UniquePtr<Tracked>>);
static_assert(std::is_nothrow_move_constructible_v<UniquePtr<Tracked>>);
static_assert(std::is_constructible_v<UniquePtr<Animal>, UniquePtr<Dog>&&>);
static_assert(!std::is_constructible_v<UniquePtr<Dog>, UniquePtr<Animal>&&>);
static_assert(!std::is_constructible_v<UniquePtr<Animal>, UniquePtr<Dog>&>);   // 복사로는 안 됨
static_assert(!std::is_constructible_v<UniquePtr<Tracked>, UniquePtr<Dog>&&>);
static_assert(!std::is_convertible_v<Tracked*, UniquePtr<Tracked>>);   // 날 포인터에서는 explicit

static void testUniquePtr() {
    resetCounts();
    {
        UniquePtr<Tracked> a;
        CHECK(a == nullptr && nullptr == a);
        CHECK(!(a != nullptr));
        CHECK(a.get() == nullptr);
        UniquePtr<Tracked> n(nullptr);
        CHECK(!n);
        CHECK(a == n);   // 둘 다 비면 같음
    }
    CHECK(g_c.live() == 0 && g_c.dead == 0);

    {
        UniquePtr<Tracked> a = makeUnique<Tracked>(11);
        CHECK(a != nullptr && nullptr != a);
        CHECK(a->v == 11 && (*a).v == 11);
        CHECK(g_c.made == 1 && g_c.copied == 0 && g_c.moved == 0);
        Tracked* raw = a.get();
        UniquePtr<Tracked> b(std::move(a));
        CHECK(a == nullptr && b.get() == raw);
        CHECK(g_c.moved == 0);   // 포인터만 옮김
        UniquePtr<Tracked> c = makeUnique<Tracked>(12);
        c = std::move(b);   // 12 해제
        CHECK(g_c.dead == 1 && c->v == 11 && b == nullptr);
        UniquePtr<Tracked>& same = c;
        c = std::move(same);
        CHECK(g_c.dead == 1 && c.get() == raw);

        // reset(p)·reset()·= nullptr
        c.reset(new Tracked(13));
        CHECK(g_c.dead == 2 && c->v == 13);
        c.reset(nullptr);
        CHECK(g_c.dead == 3 && c == nullptr);
        c.reset(new Tracked(14));
        c = nullptr;
        CHECK(g_c.dead == 4 && c == nullptr);
        c.reset();
        CHECK(g_c.dead == 4);

        // swap(빈 것과, 둘 다 찬 것, 자기 자신)
        UniquePtr<Tracked> x = makeUnique<Tracked>(21);
        UniquePtr<Tracked> y;
        Tracked* xr = x.get();
        x.swap(y);
        CHECK(x == nullptr && y.get() == xr);
        UniquePtr<Tracked> z = makeUnique<Tracked>(22);
        Tracked* zr = z.get();
        y.swap(z);
        CHECK(y.get() == zr && z.get() == xr);
        y.swap(y);
        CHECK(y.get() == zr && y->v == 22);
        CHECK(g_c.dead == 4);
        CHECK(y != z);

        // release 는 해제하지 않음
        Tracked* rel = z.release();
        CHECK(z == nullptr && rel == xr && g_c.dead == 4);
        delete rel;
        CHECK(g_c.dead == 5);
    }
    CHECK(g_c.live() == 0);
    CHECK(g_c.copied == 0 && g_c.moved == 0);

    // makeUnique 는 인자를 전달(rvalue 는 이동)
    resetCounts();
    {
        Tracked src(5);
        UniquePtr<Tracked> m = makeUnique<Tracked>(std::move(src));
        CHECK(m->v == 5 && g_c.moved == 1 && g_c.copied == 0);
        UniquePtr<Tracked> k = makeUnique<Tracked>(*m);
        CHECK(k->v == 5 && g_c.copied == 1);
    }
    CHECK(g_c.live() == 0);

    // 파생 → 기반: 실제 타입 소멸자
    resetCounts();
    g_baseDtor = g_derDtor = 0;
    {
        UniquePtr<Dog> d = makeUnique<Dog>();
        Dog* dr = d.get();
        UniquePtr<Animal> a(std::move(d));
        CHECK(d == nullptr);
        CHECK(a.get() == static_cast<Animal*>(dr));
        CHECK(a->legs() == 4);
        CHECK(!(a == UniquePtr<Dog>()));   // 다른 타입끼리 견줌
        UniquePtr<Animal> b = makeUnique<Animal>();
        b = makeUnique<Dog>();   // 옛 Animal 해제 후 Dog 를 받음
        CHECK(g_baseDtor == 1 && g_derDtor == 0);
        CHECK(b->legs() == 4);
        UniquePtr<Dog> e = makeUnique<Dog>();
        b = std::move(e);
        CHECK(g_baseDtor == 2 && g_derDtor == 1);
        CHECK(e == nullptr);
    }
    CHECK(g_baseDtor == 4 && g_derDtor == 3);
    CHECK(g_c.live() == 0);

    // 배열 판
    resetCounts();
    {
        UniquePtr<Tracked[]> arr = makeUnique<Tracked[]>(3);
        CHECK(arr != nullptr);
        CHECK(g_c.made == 3);
        arr[0].v = 1;
        arr[2].v = 3;
        CHECK(arr[0].v == 1 && arr[1].v == 0 && arr[2].v == 3);
        UniquePtr<Tracked[]> b(std::move(arr));
        CHECK(arr == nullptr && b[2].v == 3);
        b.reset(new Tracked[2]);
        CHECK(g_c.dead == 3);   // delete[] 로 셋 모두
        UniquePtr<Tracked[]> c;
        c.swap(b);
        CHECK(b == nullptr && c != nullptr);
        c = nullptr;   // 배열 판은 nullptr 생성 + 이동 대입
        CHECK(g_c.dead == 5);
        Tracked* raw = new Tracked[4];
        UniquePtr<Tracked[]> d(raw);
        Tracked* back = d.release();
        CHECK(back == raw && d == nullptr && g_c.dead == 5);
        delete[] back;
        CHECK(g_c.dead == 9);

        // 값 초기화(수는 0)
        UniquePtr<int[]> z = makeUnique<int[]>(16);
        bool zero = true;
        for (int i = 0; i < 16; ++i) { zero = zero && z[size_t(i)] == 0; }
        CHECK(zero);
        UniquePtr<int[]> empty0 = makeUnique<int[]>(0);
        CHECK(empty0 != nullptr);   // new int[0]() 도 포인터는 있음
    }
    CHECK(g_c.live() == 0);
}

// ---------------------------------------------------------------- DeepCopy

// 시험용 unique 본체: Tracked 하나를 힙에 들고 clone() 으로 깊은 복사.
class OneCore {
public:
    OneCore() noexcept = default;
    explicit OneCore(int v) : p_(new Tracked(v)) {}
    OneCore(const OneCore&) = delete;
    OneCore& operator=(const OneCore&) = delete;
    OneCore(OneCore&& o) noexcept : p_(o.p_) { o.p_ = nullptr; }
    OneCore& operator=(OneCore&& o) noexcept {
        if (this != &o) {
            delete p_;
            p_ = o.p_;
            o.p_ = nullptr;
        }
        return *this;
    }
    ~OneCore() { delete p_; }
    OneCore clone() const {
        OneCore r;
        if (p_) { r.p_ = new Tracked(*p_); }
        return r;
    }
    const Tracked* ptr() const { return p_; }
    int value() const { return p_ ? p_->v : -100; }
    void set(int v) { p_->v = v; }
private:
    Tracked* p_ = nullptr;
};
using Deep = detail::DeepCopy<OneCore>;

static_assert(std::is_copy_constructible_v<Deep>);
static_assert(std::is_copy_assignable_v<Deep>);
static_assert(std::is_nothrow_move_constructible_v<Deep>);
static_assert(std::is_nothrow_move_assignable_v<Deep>);
static_assert(std::is_base_of_v<OneCore, Deep>);   // unique 판을 받는 자리에 그대로 넘어감

static void testDeepCopy() {
    resetCounts();
    {
        Deep a(5);
        CHECK(a.value() == 5 && g_c.made == 1);
        Deep b(a);
        CHECK(b.value() == 5 && b.ptr() != a.ptr());
        CHECK(g_c.copied == 1);
        b.set(6);
        CHECK(a.value() == 5 && b.value() == 6);

        Deep c(9);
        c = a;   // 옛 9 해제, 5 를 깊은 복사
        CHECK(c.value() == 5 && c.ptr() != a.ptr());
        CHECK(g_c.copied == 2 && g_c.dead == 1);
        const Deep& sa = a;
        a = sa;   // 자기 복사 대입은 아무것도 안 함
        CHECK(a.value() == 5 && g_c.copied == 2 && g_c.dead == 1);

        // 이동은 옮김(복사 없음)
        const Tracked* ap = a.ptr();
        Deep d(std::move(a));
        CHECK(d.ptr() == ap && a.ptr() == nullptr);
        c = std::move(d);   // 옛 c 해제
        CHECK(c.ptr() == ap && d.ptr() == nullptr && g_c.dead == 2);
        CHECK(g_c.copied == 2);

        // Base 에서 옮겨 옴(생성·대입)
        OneCore core(7);
        const Tracked* cp = core.ptr();
        Deep e(std::move(core));
        CHECK(e.ptr() == cp && core.ptr() == nullptr);
        OneCore core2(8);
        e = std::move(core2);
        CHECK(e.value() == 8 && g_c.dead == 3);

        // 빈 것의 복사
        Deep empty;
        Deep e2(empty);
        CHECK(e2.ptr() == nullptr);
        e = empty;
        CHECK(e.ptr() == nullptr && g_c.dead == 4);
    }
    CHECK(g_c.live() == 0);

    // 실제 컨테이너: DeepCopyArray
    resetCounts();
    {
        DeepCopyArray<Tracked> a;
        a.reserve(4);
        a.emplaceBack(1);
        a.emplaceBack(2);
        a.emplaceBack(3);
        const int copiedBefore = g_c.copied;
        DeepCopyArray<Tracked> b(a);
        CHECK(b.size() == 3 && b[0].v == 1 && b[2].v == 3);
        CHECK(g_c.copied - copiedBefore == 3);
        CHECK(b.data() != a.data());
        b[1].v = 20;
        CHECK(a[1].v == 2);
        DeepCopyArray<Tracked> c;
        c.emplaceBack(9);
        c = a;
        CHECK(c.size() == 3 && c[1].v == 2 && c.data() != a.data());
        const auto* ad = a.data();
        DeepCopyArray<Tracked> d(std::move(a));
        CHECK(d.data() == ad && a.size() == 0);
        Array<Tracked> u = b.clone();   // DEEP_COPY 판도 clone() 을 그대로
        CHECK(u.size() == 3 && u[1].v == 20);
    }
    CHECK(g_c.live() == 0);
}

// ---------------------------------------------------------------- Cow

// 시험용 COW 본체: 할당 머리에 참조 수, 값 하나.
static int g_blocks = 0;
struct Block {
    uint32_t refs = 1;
    Tracked val;
    explicit Block(int v) : val(v) { ++g_blocks; }
    explicit Block(const Tracked& t) : val(t) { ++g_blocks; }
    ~Block() { --g_blocks; }
};
class BoxCore {
public:
    BoxCore() noexcept = default;
    explicit BoxCore(int v) : b_(new Block(v)) {}
    BoxCore(const BoxCore&) = delete;
    BoxCore& operator=(const BoxCore&) = delete;
    BoxCore(BoxCore&& o) noexcept : b_(o.b_) { o.b_ = nullptr; }
    BoxCore& operator=(BoxCore&& o) noexcept {
        if (this != &o) {
            delete b_;
            b_ = o.b_;
            o.b_ = nullptr;
        }
        return *this;
    }
    ~BoxCore() { delete b_; }
    BoxCore clone() const {
        BoxCore r;
        if (b_) { r.b_ = new Block(b_->val); }
        return r;
    }
    const void* id() const { return b_; }
    int value() const { return b_ ? b_->val.v : -100; }
    void set(int v) { b_->val.v = v; }
    size_t size() const noexcept { return b_ ? 1 : 0; }
    bool empty() const noexcept { return b_ == nullptr; }
    // Cow::swap 이 부름(yr_cow.h 의 「갖출 것」 목록에는 없음)
    void swap(BoxCore& o) noexcept {
        Block* t = b_;
        b_ = o.b_;
        o.b_ = t;
    }
protected:
    uint32_t* cowRefs() const noexcept { return b_ ? &b_->refs : nullptr; }
    BoxCore cowShare() const noexcept {
        BoxCore r;
        r.b_ = b_;
        return r;
    }
    void cowForget() noexcept { b_ = nullptr; }
private:
    Block* b_ = nullptr;
};
using Box = detail::Cow<BoxCore>;

static_assert(std::is_nothrow_copy_constructible_v<Box>);
static_assert(std::is_nothrow_copy_assignable_v<Box>);
static_assert(std::is_nothrow_move_constructible_v<Box>);
static_assert(!std::is_convertible_v<Box*, BoxCore*>);   // 비 const API 는 가려짐(private 상속)

static void testCow() {
    resetCounts();
    g_blocks = 0;
    {
        Box e;
        CHECK(e.useCount() == 0 && e.empty() && e.size() == 0);
        Box e2(e);
        CHECK(e2.useCount() == 0);

        Box a(7);
        CHECK(a.useCount() == 1 && a->value() == 7 && g_blocks == 1);
        Box b(a);   // 공유: 참조 수만 올림
        CHECK(a.useCount() == 2 && b.useCount() == 2);
        CHECK(a->id() == b->id());
        CHECK(g_c.copied == 0 && g_blocks == 1);
        Box c;
        c = b;
        CHECK(a.useCount() == 3 && c->id() == a->id());

        // 같은 할당끼리 대입·자기 대입: 참조 수 그대로
        c = a;
        CHECK(a.useCount() == 3 && g_blocks == 1);
        const Box& sc = c;
        c = sc;
        CHECK(a.useCount() == 3);

        // 쓰면 떼어 냄: 값 하나 복사, 남은 쪽 참조 수 내림
        b.edit()->set(9);
        CHECK(g_c.copied == 1 && g_blocks == 2);
        CHECK(b.useCount() == 1 && a.useCount() == 2 && c.useCount() == 2);
        CHECK(a->value() == 7 && c->value() == 7 && b->value() == 9);
        CHECK(b->id() != a->id());

        // 혼자 쥐면 쓰기에 복사 없음
        const void* bid = b->id();
        b.edit()->set(10);
        CHECK(g_c.copied == 1 && b->id() == bid && b->value() == 10);

        // 공유 중인 쪽에 다른 것을 대입: 옛 것은 내림만(해제 없음)
        c = b;
        CHECK(a.useCount() == 1 && b.useCount() == 2 && g_blocks == 2);
        // 마지막 소유자 대입: 옛 것 해제
        a = b;
        CHECK(g_blocks == 1 && b.useCount() == 3);
        CHECK(g_c.dead == 1);   // 7 이 든 Tracked 하나

        // 이동: 참조 수 그대로, 원래 것은 빔
        Box m(std::move(a));
        CHECK(a.useCount() == 0 && m.useCount() == 3);
        Box solo(42);
        CHECK(g_blocks == 2);
        solo = std::move(m);   // solo 의 옛 42 해제
        CHECK(g_blocks == 1 && solo.useCount() == 3 && m.useCount() == 0);
        Box& ss = solo;
        solo = std::move(ss);   // 자기 이동은 아무것도 안 함
        CHECK(solo.useCount() == 3 && solo->value() == 10);
        // 공유 중인 쪽에 이동 대입: 옛 것은 내림만
        Box other(5);
        c = std::move(other);
        CHECK(solo.useCount() == 2 && c->value() == 5 && g_blocks == 2);

        // 빈 것에 쓰기: 할당 없이 그대로
        Box z;
        CHECK(z.edit() != nullptr && z.useCount() == 0);

        // 빈 것을 대입하면 내림
        b = z;
        CHECK(solo.useCount() == 1 && b.useCount() == 0);

        // swap: 상태 칸만
        const void* sid = solo->id();
        const void* cid = c->id();
        solo.swap(c);
        CHECK(solo->id() == cid && c->id() == sid && solo.useCount() == 1 && c.useCount() == 1);

        // Base 에서 옮겨 옴
        BoxCore core(3);
        Box fromCore(std::move(core));
        CHECK(fromCore.useCount() == 1 && fromCore->value() == 3 && core.empty());
    }
    CHECK(g_blocks == 0);
    CHECK(g_c.live() == 0);

    // 소멸 순서와 무관하게 마지막 하나가 해제
    resetCounts();
    {
        Box* a = new Box(1);
        Box* b = new Box(*a);
        Box* c = new Box(*b);
        delete b;
        CHECK(a->useCount() == 2 && g_blocks == 1);
        delete a;
        CHECK(c->useCount() == 1 && g_blocks == 1 && (*c)->value() == 1);
        delete c;
        CHECK(g_blocks == 0);
    }
    CHECK(g_c.live() == 0);

    // 실제 컨테이너: CowArray
    resetCounts();
    {
        CowArray<Tracked> a;
        CHECK(a.useCount() == 0);
        a.edit()->reserve(4);
        a.edit()->emplaceBack(1);
        a.edit()->emplaceBack(2);
        a.edit()->emplaceBack(3);
        CHECK(a.useCount() == 1 && a.size() == 3);
        const int copiedBefore = g_c.copied;
        const int movedBefore = g_c.moved;
        CowArray<Tracked> b(a);
        CowArray<Tracked> c = b;
        CHECK(a.useCount() == 3 && b->data() == a->data());
        CHECK(g_c.copied == copiedBefore && g_c.moved == movedBefore);
        int sum = 0;
        for (const Tracked& t : b) { sum += t.v; }
        CHECK(sum == 6 && b[2].v == 3);

        b.edit()->pushBack(Tracked(4));   // 떼어 냄: 원소 셋 복사(+ 넣은 것)
        CHECK(g_c.copied - copiedBefore == 3);
        CHECK(a.useCount() == 2 && b.useCount() == 1);
        CHECK(a.size() == 3 && b.size() == 4 && b[3].v == 4);
        CHECK(b->data() != a->data());
        (*c.edit())[0].v = 100;   // c 도 떼어 냄 → a 는 혼자
        CHECK(a.useCount() == 1 && c.useCount() == 1 && a[0].v == 1 && c[0].v == 100);
        const int copiedNow = g_c.copied;
        (*a.edit())[1].v = 50;   // 혼자 쥔 a 는 복사 없음
        CHECK(g_c.copied == copiedNow && a[1].v == 50);

        b = a;
        CHECK(a.useCount() == 2 && b.size() == 3);
        CowArray<Tracked> m(std::move(b));
        CHECK(b.useCount() == 0 && m.useCount() == 2);
    }
    CHECK(g_c.live() == 0);
}

int main() {
    testUnique();
    testUniquePtr();
    testDeepCopy();
    testCow();
    std::printf("ownership: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
