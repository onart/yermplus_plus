// 타입 지운 부품 저장소 SoftManager(spec-51 JR1) CPU 단위 시험. tests/unit/softmanager/build.bat 이 MSVC 로 직접 빌드합니다.
//   ① 대조: 같은 무작위 붙이기·떼기·엔티티 죽이기·수거·훑기(콜백 안 변경 포함) 수열을 Manager<T, 0, 0, R> 과 SoftManager 에 거울로 돌려
//      네 수거 정책 모두 dense 순서·태그·Stats·update/onDestroy/훑기 기록이 같은지. SoftManager 쪽은 자리마다 살아 있는 값이 하나인지도.
//   ② update 주기: 프레임(0)·고정 스텝·NEVER 가 Manager 와 같은 횟수·dt.
//   ③ 가장자리: 모자란 ops, 지운 뒤 Pointer, 정렬 64·크기 0, 조각 여럿·트림, ManagerManager::finalize.
// 알림(YR_DEBUG_ALERT)을 일부러 내는 칸이 있어 NDEBUG 로 빌드합니다. 돌연변이 시험은 YR_MUT 갈래를 src 사본에 넣어 같은 시험으로 돌립니다(build.bat mut).

#include "../../../src/core/yr_soft_manager.h"
#include "../../../src/core/yr_update.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
/// YR_STOP_FIRST 가 있으면 첫 실패에서 끝냅니다(돌연변이 판정).
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static uint64_t nextRand(uint64_t* s) {
    uint64_t x = *s;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    *s = x;
    return x;
}

// ---------------------------------------------------------------- 두 쪽의 공통 틀

static constexpr int N_ENT = 24;          // 0 번은 닻(늘 붙어 있어 Manager 가 자멸하지 않음)
static constexpr int TRACE_MAX = 1 << 18;
/// 트림 패스(ManagerManager 의 10초 주기)를 한 번 이상 지나게 함. Updator 는 한 번에 250ms 까지만 나아가므로 나눠 부름.
static void passTrim() {
    for (int i = 0; i < 41; ++i) { Updator::update(Duration::ms(250)); }
}

/// 한 쪽(Manager 또는 SoftManager)의 세계. 엔티티·기록·콜백 난수가 쪽마다 따로라 서로 섞이지 않습니다.
struct World {
    Entity ents[N_ENT];
    uint64_t rng = 0x9E3779B97F4A7C15ull;   // 콜백 안 결정용. 같은 순서로 불리면 두 쪽이 같은 수를 뽑음
    int nextTag = 1;
    int* trace = new int[TRACE_MAX];   // 스택에 두는 시험 쪽도 있어 힙에
    int traceLen = 0;
    World() = default;
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    ~World() { delete[] trace; }
    void rec(int a, int b, int c) {
        if (traceLen + 3 > TRACE_MAX) { return; }
        trace[traceLen++] = a; trace[traceLen++] = b; trace[traceLen++] = c;
    }
};

/// 두 쪽을 같은 말로 부르는 틀. 값의 첫 칸이 int tag 라서 part 를 int* 로 봅니다.
struct Side {
    World w;
    virtual ~Side() {}
    virtual int* add(const Entity& e) = 0;
    virtual int* get(const Entity& e) = 0;
    virtual void remove(const Entity& e) = 0;
    virtual void each(void (*fn)(void* user, void* part, const Entity& e), void* user) = 0;
    virtual void stats(size_t* live, size_t* slots, size_t* tombs) = 0;
};

static int entIndex(const World& w, const Entity& e) {
    for (int k = 0; k < N_ENT; ++k) { if (w.ents[k] == e) { return k; } }
    return -1;
}

/// 새로 붙였을 때만 태그를 씀(이미 있으면 그대로).
static void addTagged(Side* s, int k) {
    if (s->get(s->w.ents[k])) { return; }
    int* t = s->add(s->w.ents[k]);
    if (t) { *t = s->w.nextTag++; }
}

static void eachMutating(void* user, void* part, const Entity& e);

static void onUpdateCommon(Side* s, int* part, size_t dt, const Entity& e) {
    World& w = s->w;
    w.rec(1, *part, int(dt / 1000) * 64 + entIndex(w, e) + 1);
    const uint64_t r = nextRand(&w.rng);
    const int k = 1 + int((r >> 8) % (N_ENT - 1));
    switch (r % 48) {
        case 0: s->remove(w.ents[k]); break;
        case 1: addTagged(s, k); break;
        case 2: w.ents[k].destroy(); break;
        case 3: if (entIndex(w, e) != 0) { s->remove(e); } break;   // 닻은 남김
        case 4: s->each(eachMutating, s); break;                      // 도는 중 겹친 훑기
        default: break;
    }
}

static void onDestroyCommon(Side* s, int* part, const Entity& e) {
    World& w = s->w;
    w.rec(2, *part, entIndex(w, e) + 1);
    const uint64_t r = nextRand(&w.rng);
    const int k = 1 + int((r >> 8) % (N_ENT - 1));
    switch (r % 12) {
        case 0: s->remove(w.ents[k]); break;
        case 1: addTagged(s, k); break;
        case 2: w.ents[k].destroy(); break;
        case 3: s->each(eachMutating, s); break;   // onDestroy 안 훑기
        default: break;
    }
}

/// 훑기 콜백(변경 포함). user = Side*.
static void eachMutating(void* user, void* part, const Entity& e) {
    Side* s = static_cast<Side*>(user);
    World& w = s->w;
    w.rec(3, *static_cast<int*>(part), entIndex(w, e) + 1);
    const uint64_t r = nextRand(&w.rng);
    const int k = 1 + int((r >> 8) % (N_ENT - 1));
    switch (r % 10) {
        case 0: s->remove(w.ents[k]); break;
        case 1: addTagged(s, k); break;
        case 2: if (entIndex(w, e) != 0) { s->remove(e); } break;
        default: break;
    }
}

/// 상태 사진: dense 순서의 (태그, 엔티티 번호).
struct Snap {
    int v[4096];
    int n = 0;
};
static void eachSnap(void* user, void* part, const Entity& e) {
    void** pair = static_cast<void**>(user);
    Snap* s = static_cast<Snap*>(pair[0]);
    const World* w = static_cast<const World*>(pair[1]);
    if (s->n + 2 > 4096) { return; }
    s->v[s->n++] = *static_cast<int*>(part);
    s->v[s->n++] = entIndex(*w, e);
}

// ---------------------------------------------------------------- Manager 쪽

template<Reap R> struct HardVal;
template<Reap R> struct HardSide;
template<Reap R> static HardSide<R>* g_hard = nullptr;

template<Reap R>
struct HardVal {
    int tag = 0;
    void update(size_t dt, const Entity& e) { onUpdateCommon(g_hard<R>, &tag, dt, e); }
    void onDestroy(const Entity& e) { onDestroyCommon(g_hard<R>, &tag, e); }
};

template<Reap R>
struct HardSide final : Side {
    using M = Manager<HardVal<R>, 0, 0, R>;
    int* add(const Entity& e) override {
        typename M::Pointer p = e.template addComponent<HardVal<R>, 0, 0, R>();
        return p ? &p->tag : nullptr;
    }
    int* get(const Entity& e) override {
        typename M::Pointer p = e.template getComponent<HardVal<R>, 0, 0, R>();
        return p ? &p->tag : nullptr;
    }
    void remove(const Entity& e) override { e.template removeComponent<HardVal<R>, 0, 0, R>(); }
    void each(void (*fn)(void* user, void* part, const Entity& e), void* user) override { M::each(fn, user); }
    void stats(size_t* live, size_t* slots, size_t* tombs) override {
        const typename M::Stats s = M::stats();
        *live = s.live; *slots = s.slots; *tombs = s.tombs;
    }
};

// ---------------------------------------------------------------- SoftManager 쪽

static constexpr uint64_t LIVE = 0x5AFE5AFE12345678ull;
static constexpr uint64_t DEAD = 0xDEADDEADDEADDEADull;

struct SoftVal {
    int tag;
    uint32_t pad;
    uint64_t magic;
};

/// 값 하나하나의 생사를 셉니다. 자리마다 살아 있는 값이 하나인지(늘 values == slots), 산 값 위에 짓거나 죽은 값을 지우지 않는지.
struct ValueBook {
    long long values = 0;
    int magicErr = 0;
    int constructs = 0;
    int moves = 0;
};

struct SoftSide final : Side {
    SoftManager* store = nullptr;
    ValueBook book;
    int* add(const Entity& e) override { return static_cast<int*>(store->add(e).get()); }
    int* get(const Entity& e) override { return static_cast<int*>(store->get(e).get()); }
    void remove(const Entity& e) override { store->remove(e); }
    void each(void (*fn)(void* user, void* part, const Entity& e), void* user) override { store->each(fn, user); }
    void stats(size_t* live, size_t* slots, size_t* tombs) override {
        const SoftManager::Stats s = store->stats();
        *live = s.live; *slots = s.slots; *tombs = s.tombs;
    }
};

static ValueBook* bookOf(void* user) { return &static_cast<SoftSide*>(user)->book; }

static void softConstruct(void* user, void* at) {
    ValueBook* b = bookOf(user);
    if (static_cast<SoftVal*>(at)->magic == LIVE) { ++b->magicErr; }
    ::new (at) SoftVal{ 0, 0, LIVE };
    ++b->values;
    ++b->constructs;
}
static void softMove(void* user, void* at, void* from) {
    ValueBook* b = bookOf(user);
    SoftVal* f = static_cast<SoftVal*>(from);
    if (static_cast<SoftVal*>(at)->magic == LIVE) { ++b->magicErr; }
    if (f->magic != LIVE) { ++b->magicErr; }
    ::new (at) SoftVal{ f->tag, 0, LIVE };
    f->tag = -7;   // 옮겨진 값(살아 있음). 보이면 틀림
    ++b->values;
    ++b->moves;
}
static void softDestroy(void* user, void* at) {
    ValueBook* b = bookOf(user);
    SoftVal* v = static_cast<SoftVal*>(at);
    if (v->magic != LIVE) { ++b->magicErr; }
    v->magic = DEAD;
    --b->values;
}
static void softUpdate(void* user, void* part, size_t dt, const Entity& e) {
    onUpdateCommon(static_cast<SoftSide*>(user), static_cast<int*>(part), dt, e);
}
static void softOnDestroy(void* user, void* part, const Entity& e) {
    onDestroyCommon(static_cast<SoftSide*>(user), static_cast<int*>(part), e);
}
/// updateAll(spec-57 JO4b) 꼴: Cursor 로 받은 차례마다 같은 update — Manager 와 맞대면 차례·묘비 건너뛰기·도는 중 붙인 것이 같아야 함.
static void softUpdateAll(void* user, SoftManager::Cursor& c, size_t dt) {
    void* part = nullptr;
    const Entity* e = nullptr;
    while (c.next(&part, &e)) { onUpdateCommon(static_cast<SoftSide*>(user), static_cast<int*>(part), dt, *e); }
}

static SoftManager::Ops softOps(SoftSide* side) {
    SoftManager::Ops o;
    o.size = sizeof(SoftVal);
    o.align = alignof(SoftVal);
    o.user = side;
    o.construct = softConstruct;
    o.moveConstruct = softMove;
    o.destroy = softDestroy;
    o.update = softUpdate;
    o.onDestroy = softOnDestroy;
    return o;
}

// ---------------------------------------------------------------- ① 대조

static bool sameSnap(Side* a, Side* b) {
    static Snap sa, sb;
    sa.n = 0; sb.n = 0;
    void* pa[2] = { &sa, &a->w };
    void* pb[2] = { &sb, &b->w };
    a->each(eachSnap, pa);
    b->each(eachSnap, pb);
    if (sa.n != sb.n) { return false; }
    return std::memcmp(sa.v, sb.v, sizeof(int) * size_t(sa.n)) == 0;
}

static const char* reapName(Reap r) {
    switch (r) {
        case Reap::SwapPop: return "SwapPop";
        case Reap::MarkCompact: return "MarkCompact";
        case Reap::MarkOnly: return "MarkOnly";
        case Reap::Compact: return "Compact";
    }
    return "?";
}

template<Reap R>
static void compareRun(uint64_t seed, int steps, bool all = false) {
    HardSide<R>* hard = new HardSide<R>;
    SoftSide* soft = new SoftSide;
    g_hard<R> = hard;
    SoftManager::Ops ops = softOps(soft);
    if (all) {
        ops.update = nullptr;
        ops.updateAll = softUpdateAll;
    }
    soft->store = new SoftManager(ops, 0, 0, R);
    CHECK(soft->store->valid());
    Side* sides[2] = { hard, soft };

    for (int s = 0; s < 2; ++s) {
        for (int k = 0; k < N_ENT; ++k) { sides[s]->w.ents[k] = Entity(); }
        addTagged(sides[s], 0);   // 닻
    }

    uint64_t rng = seed;
    bool diverged = false;
    for (int step = 0; step < steps && !diverged; ++step) {
        const uint64_t r = nextRand(&rng);
        const int k = 1 + int((r >> 16) % (N_ENT - 1));
        const int op = int(r % 100);
        for (int s = 0; s < 2; ++s) {
            Side* sd = sides[s];
            if (op < 35) { addTagged(sd, k); }
            else if (op < 50) { sd->remove(sd->w.ents[k]); }
            else if (op < 58) { sd->w.ents[k].destroy(); }
            else if (op < 68) { sd->each(eachMutating, sd); }
            else if (op < 69 && s == 0) { passTrim(); }
            else if (op >= 69 && s == 0) { Updator::update(Duration::ms(1)); }
        }
        // 죽은 엔티티 자리는 새 엔티티로(두 쪽 같은 자리)
        for (int s = 0; s < 2; ++s) {
            for (int q = 1; q < N_ENT; ++q) {
                if (!sides[s]->w.ents[q].isAlive()) { sides[s]->w.ents[q] = Entity(); }
            }
        }

        size_t hl, hs, ht, sl, ss, st;
        hard->stats(&hl, &hs, &ht);
        soft->stats(&sl, &ss, &st);
        const bool ok = hl == sl && hs == ss && ht == st && sameSnap(hard, soft)
            && hard->w.traceLen == soft->w.traceLen
            && std::memcmp(hard->w.trace, soft->w.trace, sizeof(int) * size_t(hard->w.traceLen)) == 0
            && soft->book.values == (long long)ss && soft->book.magicErr == 0;
        if (!ok) {
            std::printf("  %s diverged at step %d (op %d): live %zu/%zu slots %zu/%zu tombs %zu/%zu trace %d/%d values %lld magicErr %d\n",
                        reapName(R), step, op, hl, sl, hs, ss, ht, st, hard->w.traceLen, soft->w.traceLen,
                        soft->book.values, soft->book.magicErr);
            diverged = true;
        }
    }
    CHECK(!diverged);
    // 의미 있는 수열이었는지(옮김·기록이 실제로 일어남)
    CHECK(soft->w.traceLen > 1000);
    if (R == Reap::SwapPop || R == Reap::Compact || R == Reap::MarkCompact) { CHECK(soft->book.moves > 0); }
    std::printf("  %s%s: %d steps, trace %d, constructs %d, moves %d\n", reapName(R), all ? " updateAll" : "", steps, soft->w.traceLen,
                soft->book.constructs, soft->book.moves);

    // 정리: 모두 죽이고 수거하면 Manager 는 자멸, SoftManager 는 빈 채 남음
    for (int s = 0; s < 2; ++s) {
        for (int q = 0; q < N_ENT; ++q) { sides[s]->w.ents[q].destroy(); }
    }
    for (int i = 0; i < 4; ++i) { Updator::update(Duration::ms(1)); }
    CHECK(!Manager<HardVal<R>, 0, 0, R>::stats().exists);
    const SoftManager::Stats fs = soft->store->stats();
    CHECK(fs.live == 0);
    delete soft->store;
    CHECK(soft->book.values == 0);
    CHECK(soft->book.magicErr == 0);
    g_hard<R> = nullptr;
    delete hard;
    delete soft;
}

// ---------------------------------------------------------------- ② update 주기

static int g_fixedHardCalls = 0;
static size_t g_fixedHardDt = 0;
static int g_neverHardCalls = 0;
struct FixedHard {
    int tag = 0;
    void update(size_t dt, const Entity&) { ++g_fixedHardCalls; g_fixedHardDt = dt; }
};
struct NeverHard {
    int tag = 0;
    void update(size_t, const Entity&) { ++g_neverHardCalls; }
};

struct CountBook {
    int calls = 0;
    size_t lastDt = 0;
};
static void countConstruct(void*, void* at) { ::new (at) SoftVal{ 0, 0, LIVE }; }
static void countMove(void*, void* at, void* from) { ::new (at) SoftVal{ static_cast<SoftVal*>(from)->tag, 0, LIVE }; }
static void countDestroy(void*, void* at) { static_cast<SoftVal*>(at)->magic = DEAD; }
static void countUpdate(void* user, void*, size_t dt, const Entity&) {
    CountBook* b = static_cast<CountBook*>(user);
    ++b->calls;
    b->lastDt = dt;
}

static SoftManager::Ops countOps(CountBook* b) {
    SoftManager::Ops o;
    o.size = sizeof(SoftVal);
    o.align = alignof(SoftVal);
    o.user = b;
    o.construct = countConstruct;
    o.moveConstruct = countMove;
    o.destroy = countDestroy;
    o.update = countUpdate;
    return o;
}

static void testPeriods() {
    Entity e;
    CountBook frame, fixed, never;
    SoftManager* sFrame = new SoftManager(countOps(&frame), 0, 0, Reap::SwapPop);
    SoftManager* sFixed = new SoftManager(countOps(&fixed), 5, 0, Reap::SwapPop);
    SoftManager* sNever = new SoftManager(countOps(&never), NEVER, 0, Reap::SwapPop);
    sFrame->add(e); sFixed->add(e); sNever->add(e);
    g_fixedHardCalls = 0;
    e.addComponent<FixedHard, 5>();
    for (int i = 0; i < 23; ++i) { Updator::update(Duration::ms(1)); }
    CHECK(frame.calls == 23);
    CHECK(frame.lastDt == 1000000);
    CHECK(fixed.calls == 4);
    CHECK(fixed.calls == g_fixedHardCalls);
    CHECK(fixed.lastDt == 5000000);
    CHECK(fixed.lastDt == g_fixedHardDt);
    CHECK(never.calls == 0);
    // NEVER 인 Manager 도 부르지 않음
    g_neverHardCalls = 0;
    e.addComponent<NeverHard, NEVER>();
    for (int i = 0; i < 5; ++i) { Updator::update(Duration::ms(1)); }
    CHECK(g_neverHardCalls == 0);
    // 지운 저장소의 Updatee 는 더 불리지 않음
    const int before = frame.calls;
    delete sFrame;
    for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }
    CHECK(frame.calls == before);
    CHECK(fixed.calls > 4);
    delete sFixed;
    delete sNever;
    e.destroy();
    for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }
}

// tickBegin·tickEnd(spec-57 JO1): update 한 번에 루프 앞·뒤 한 번씩, update 는 그 사이. deferred 는 잡힌 동안 뗀 것이 있을 때만.
struct TickBook {
    int begins = 0;
    int ends = 0;
    int updates = 0;
    bool order = true;   // update 가 늘 begin 뒤·end 앞
};
static void tickBookBegin(void* user) {
    TickBook* b = static_cast<TickBook*>(user);
    b->order = b->order && b->begins == b->ends;
    ++b->begins;
}
static void tickBookEnd(void* user) {
    TickBook* b = static_cast<TickBook*>(user);
    b->order = b->order && b->begins == b->ends + 1;
    ++b->ends;
}
static void tickBookUpdate(void* user, void*, size_t, const Entity&) {
    TickBook* b = static_cast<TickBook*>(user);
    b->order = b->order && b->begins == b->ends + 1;
    ++b->updates;
}

static void tickBookAll(void* user, SoftManager::Cursor& c, size_t) {
    TickBook* b = static_cast<TickBook*>(user);
    void* part = nullptr;
    const Entity* e = nullptr;
    while (c.next(&part, &e)) {
        b->order = b->order && b->begins == b->ends + 1 && e->isAlive();
        ++b->updates;
    }
}

static void testTickBeginEnd() {
    TickBook b;
    SoftManager::Ops o;
    o.size = sizeof(SoftVal);
    o.align = alignof(SoftVal);
    o.user = &b;
    o.construct = countConstruct;
    o.moveConstruct = countMove;
    o.destroy = countDestroy;
    o.update = tickBookUpdate;
    o.tickBegin = tickBookBegin;
    o.tickEnd = tickBookEnd;
    SoftManager* s = new SoftManager(o, 0, 0, Reap::SwapPop);
    Entity e1, e2, e3;
    s->add(e1); s->add(e2); s->add(e3);
    for (int i = 0; i < 4; ++i) { Updator::update(Duration::ms(1)); }
    CHECK(b.begins == 4);
    CHECK(b.ends == 4);
    CHECK(b.updates == 12);
    CHECK(b.order);
    {
        // updateAll: update 대신 한 번, tickBegin·tickEnd 사이에서 엔티티마다 차례
        TickBook a;
        SoftManager::Ops oa = o;
        oa.user = &a;
        oa.update = nullptr;
        oa.updateAll = tickBookAll;
        SoftManager* sa = new SoftManager(oa, 0, 0, Reap::MarkCompact);
        Entity f1, f2, f3;
        sa->add(f1); sa->add(f2); sa->add(f3);
        for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }
        CHECK(a.begins == 3 && a.ends == 3 && a.updates == 9 && a.order);
        delete sa;
    }
    // deferred: 잡힌 동안 뗀 것만(SwapPop 은 pending, MarkCompact 는 rebuildList)
    CHECK(!s->deferred());
    s->hold();
    s->remove(e2);
    CHECK(s->deferred());
    s->release();
    CHECK(!s->deferred());
    delete s;
    o.update = countUpdate;
    CountBook cb;
    o.user = &cb;
    o.tickBegin = nullptr;
    o.tickEnd = nullptr;
    SoftManager* m = new SoftManager(o, 0, 0, Reap::MarkCompact);
    m->add(e1); m->add(e3);
    m->hold();
    m->remove(e1);
    CHECK(m->deferred());
    m->release();
    CHECK(!m->deferred());
    Updator::update(Duration::ms(1));
    CHECK(cb.calls == 1);
    delete m;
    e1.destroy(); e2.destroy(); e3.destroy();
    for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }
}

// ---------------------------------------------------------------- ③ 가장자리

static void testBadOps() {
    CountBook b;
    SoftManager::Ops o = countOps(&b);
    o.construct = nullptr;
    SoftManager* s1 = new SoftManager(o, 0, 0, Reap::SwapPop);
    CHECK(!s1->valid());
    Entity e;
    CHECK(!s1->add(e));
    CHECK(!s1->get(e));
    delete s1;

    o = countOps(&b);
    o.align = 12;
    SoftManager* s2 = new SoftManager(o, 0, 0, Reap::SwapPop);
    CHECK(!s2->valid());
    delete s2;

    o = countOps(&b);
    o.moveConstruct = nullptr;
    SoftManager* s6 = new SoftManager(o, 0, 0, Reap::SwapPop);
    CHECK(!s6->valid());
    delete s6;

    o = countOps(&b);
    o.destroy = nullptr;
    SoftManager* s3 = new SoftManager(o, 0, 0, Reap::SwapPop);
    CHECK(!s3->valid());
    delete s3;

    o = countOps(&b);
    SoftManager* s4 = new SoftManager(o, 0, 0, static_cast<Reap>(9));
    CHECK(!s4->valid());
    delete s4;

    o = countOps(&b);
    o.update = nullptr;   // update 없이도 됨(Tick 안 만듦)
    o.onDestroy = nullptr;
    SoftManager* s5 = new SoftManager(o, 0, 0, Reap::MarkOnly);
    CHECK(s5->valid());
    CHECK(s5->add(e));
    for (int i = 0; i < 2; ++i) { Updator::update(Duration::ms(1)); }
    CHECK(b.calls == 0);
    delete s5;
    e.destroy();
    Updator::update(Duration::ms(1));
}

static void testPointerAfterDelete() {
    SoftSide side;
    SoftManager::Ops o = softOps(&side);
    o.update = nullptr; o.onDestroy = nullptr;
    side.store = new SoftManager(o, 0, 0, Reap::MarkCompact);
    Entity a, b;
    SoftManager::Pointer pa = side.store->add(a);
    SoftManager::Pointer pb = side.store->add(b);
    static_cast<SoftVal*>(pa.get())->tag = 11;
    static_cast<SoftVal*>(pb.get())->tag = 22;
    CHECK(pa && pb);
    CHECK(pa.getEntity() == a);
    CHECK(side.store->add(a).get() == pa.get());   // 있으면 기존 것
    side.store->remove(a);
    CHECK(!pa);
    CHECK(pb && static_cast<SoftVal*>(pb.get())->tag == 22);
    delete side.store;
    side.store = nullptr;
    CHECK(!pb);                         // 지운 뒤에도 칸을 먼저 읽어 빈 것
    CHECK(side.book.values == 0);
    CHECK(side.book.magicErr == 0);
    a.destroy(); b.destroy();
    Updator::update(Duration::ms(1));
    // 죽은 엔티티·빈 핸들에는 안 붙음
    SoftManager* s = new SoftManager(o, 0, 0, Reap::SwapPop);
    CHECK(!s->add(a));
    CHECK(!s->add(Entity(nullptr)));
    delete s;
}

static void alignedConstruct(void* user, void* at) {
    ValueBook* b = static_cast<ValueBook*>(user);
    if ((reinterpret_cast<uintptr_t>(at) & 63) != 0) { ++b->magicErr; }
    std::memset(at, 0xAB, 40);
    ++b->values;
    ++b->constructs;
}
static void alignedMove(void* user, void* at, void* from) {
    ValueBook* b = static_cast<ValueBook*>(user);
    if ((reinterpret_cast<uintptr_t>(at) & 63) != 0) { ++b->magicErr; }
    std::memcpy(at, from, 40);
    ++b->values;
    ++b->moves;
}
static void alignedDestroy(void* user, void*) { --static_cast<ValueBook*>(user)->values; }

static void testAlignAndPieces() {
    ValueBook book;
    SoftManager::Ops o;
    o.size = 40; o.align = 64; o.user = &book;
    o.construct = alignedConstruct; o.moveConstruct = alignedMove; o.destroy = alignedDestroy;
    SoftManager* s = new SoftManager(o, NEVER, 0, Reap::SwapPop);
    CHECK(s->valid());
    static Entity ents[3000];
    for (int i = 0; i < 3000; ++i) { ents[i] = Entity(); }
    void* first = nullptr;
    for (int i = 0; i < 3000; ++i) {
        void* p = s->add(ents[i]).get();
        CHECK(p != nullptr);
        std::memcpy(p, &i, sizeof(int));
        if (i == 0) { first = p; }
    }
    CHECK(s->get(ents[0]).get() == first);   // 조각은 자라도 안 움직임
    CHECK(book.magicErr == 0);
    CHECK(s->stats().live == 3000);
    // 앞쪽 대부분을 떼고(SwapPop 이라 꼬리가 앞으로 옮겨짐) 값이 주인을 따라가는지
    for (int i = 0; i < 2990; ++i) { s->remove(ents[i]); }
    CHECK(s->stats().slots == 10);
    for (int i = 2990; i < 3000; ++i) {
        int v = -1;
        void* p = s->get(ents[i]).get();
        CHECK(p != nullptr);
        if (p) { std::memcpy(&v, p, sizeof(int)); }
        CHECK(v == i);
    }
    // 트림 패스(10초 주기)로 꼬리 조각을 내린 뒤 다시 자라도 값이 맞는지(내린 조각을 만지면 ASan 이 잡음)
    passTrim();
    Updator::update(Duration::ms(1));
    for (int i = 0; i < 2990; ++i) {
        void* p = s->add(ents[i]).get();
        CHECK(p != nullptr);
        if (p) { std::memcpy(p, &i, sizeof(int)); }
    }
    bool allOk = true;
    for (int i = 0; i < 3000; ++i) {
        int v = -1;
        void* p = s->get(ents[i]).get();
        if (p) { std::memcpy(&v, p, sizeof(int)); }
        if (v != i) { allOk = false; }
    }
    CHECK(allOk);
    CHECK(book.magicErr == 0);
    CHECK(book.values == 3000);
    delete s;
    CHECK(book.values == 0);

    // 크기 0: 자리는 align 하나
    ValueBook b0;
    SoftManager::Ops z;
    z.size = 0; z.align = 1; z.user = &b0;
    z.construct = +[](void* u, void*) { ++static_cast<ValueBook*>(u)->values; };
    z.moveConstruct = +[](void* u, void*, void*) { ++static_cast<ValueBook*>(u)->values; };
    z.destroy = +[](void* u, void*) { --static_cast<ValueBook*>(u)->values; };
    SoftManager* sz = new SoftManager(z, NEVER, 0, Reap::Compact);
    CHECK(sz->valid());
    for (int i = 0; i < 100; ++i) { CHECK(sz->add(ents[i])); }
    CHECK(sz->get(ents[1]).get() != sz->get(ents[2]).get());
    for (int i = 0; i < 100; i += 2) { sz->remove(ents[i]); }
    CHECK(sz->stats().live == 50 && sz->stats().slots == 50);
    CHECK(b0.values == 50);
    delete sz;
    CHECK(b0.values == 0);

    for (int i = 0; i < 3000; ++i) { ents[i].destroy(); }
    Updator::update(Duration::ms(1));
    for (int i = 0; i < 3000; ++i) { ents[i] = Entity(nullptr); }
}

/// 훑는 중에 자기·남을 떼도 끝까지 같은 원소를 보고, 뗀 것은 끝에서 반영(SwapPop·MarkOnly).
static void testEachDeferred() {
    const Reap policies[2] = { Reap::SwapPop, Reap::MarkOnly };
    for (int pi = 0; pi < 2; ++pi) {
        SoftSide side;
        SoftManager::Ops o = softOps(&side);
        o.update = nullptr; o.onDestroy = nullptr;
        side.store = new SoftManager(o, 0, 0, policies[pi]);
        Entity es[8];
        for (int i = 0; i < 8; ++i) {
            es[i] = Entity();
            static_cast<SoftVal*>(side.store->add(es[i]).get())->tag = 100 + i;
        }
        struct Ctx { SoftManager* s; Entity* es; int seen[16]; int n; int selfBefore; int selfAfter; };
        Ctx c{ side.store, es, {}, 0, -1, -2 };
        side.store->each(+[](void* u, void* part, const Entity& e) {
            Ctx* c = static_cast<Ctx*>(u);
            c->seen[c->n++] = static_cast<SoftVal*>(part)->tag;
            if (c->n == 2) { c->s->remove(c->es[0]); c->s->remove(c->es[7]); }
            if (c->n == 3) { c->s->add(Entity()); }   // 다음 훑기부터 보임(엔티티는 곧 버려지지만 컴포넌트는 남음 — 아래서 셈)
            if (c->n == 4) {
                // 자기를 떼도 이 콜백이 끝날 때까지 값은 그대로(SwapPop 은 미룬 제거, Mark 계열은 미룬 다시 짓기)
                c->selfBefore = static_cast<SoftVal*>(part)->tag;
                c->s->remove(e);
                c->selfAfter = static_cast<SoftVal*>(part)->tag;
            }
        }, &c);
        // SwapPop 은 미룬 제거라 8 개 모두, MarkOnly 는 묘비 건너뛰어 7(es[7]은 아직 안 지나감)
        CHECK(c.n == (pi == 0 ? 8 : 7));
        CHECK(c.seen[0] == 100 && c.seen[1] == 101);
        CHECK(c.selfBefore == c.seen[3] && c.selfAfter == c.selfBefore);
        CHECK(side.store->stats().live == 6);
        CHECK(!side.store->get(es[0]) && !side.store->get(es[7]));
        CHECK(side.book.values == (long long)side.store->stats().slots);
        CHECK(side.book.magicErr == 0);
        delete side.store;
        CHECK(side.book.values == 0);
        for (int i = 0; i < 8; ++i) { es[i].destroy(); }
        Updator::update(Duration::ms(1));
    }
}

/// MarkOnly 트림: 꼬리 묘비만 걷고 빈자리 목록에서 걷힌 자리를 뺌(안 빼면 다음 붙이기가 없는 자리를 씀).
static void testTrimMarkOnly() {
    SoftSide side;
    SoftManager::Ops o = softOps(&side);
    o.update = nullptr; o.onDestroy = nullptr;
    side.store = new SoftManager(o, 0, 0, Reap::MarkOnly);
    Entity es[12];
    for (int i = 0; i < 10; ++i) {
        es[i] = Entity();
        static_cast<SoftVal*>(side.store->add(es[i]).get())->tag = 200 + i;
    }
    side.store->remove(es[2]);
    side.store->remove(es[7]);
    side.store->remove(es[8]);
    side.store->remove(es[9]);
    CHECK(side.store->stats().slots == 10 && side.store->stats().tombs == 4);
    passTrim();
    Updator::update(Duration::ms(1));
    CHECK(side.store->stats().slots == 7 && side.store->stats().tombs == 1);
    CHECK(side.book.values == 7);
    es[10] = Entity();
    es[11] = Entity();
    static_cast<SoftVal*>(side.store->add(es[10]).get())->tag = 210;   // 자리 2 를 다시 씀
    CHECK(side.store->stats().slots == 7 && side.store->stats().tombs == 0);
    static_cast<SoftVal*>(side.store->add(es[11]).get())->tag = 211;   // 꼬리에 붙음
    CHECK(side.store->stats().slots == 8);
    const int want[8] = { 200, 201, 210, 203, 204, 205, 206, 211 };
    bool ok = true;
    const int keys[8] = { 0, 1, 10, 3, 4, 5, 6, 11 };
    for (int i = 0; i < 8; ++i) {
        SoftVal* v = static_cast<SoftVal*>(side.store->get(es[keys[i]]).get());
        if (!v || v->tag != want[i]) { ok = false; }
    }
    CHECK(ok);
    CHECK(side.book.values == 8 && side.book.magicErr == 0);
    delete side.store;
    CHECK(side.book.values == 0);
    for (int i = 0; i < 12; ++i) { es[i].destroy(); }
    Updator::update(Duration::ms(1));
}

/// 프로그램 종료: finalize 는 onDestroy 없이 비우고 목록에서만 빠짐. 지우는 것은 만든 쪽.
static void testFinalize() {
    SoftSide side;
    SoftManager::Ops o = softOps(&side);
    side.store = new SoftManager(o, 0, 0, Reap::MarkCompact);
    SoftSide gone;
    gone.store = new SoftManager(softOps(&gone), 0, 0, Reap::SwapPop);
    Entity a, b;
    SoftManager::Pointer pa = side.store->add(a);
    gone.store->add(b);
    delete gone.store;   // finalize 전에 지운 것은 목록에서 이미 빠짐(두 번 빼지 않음)
    gone.store = nullptr;
    const int traceBefore = side.w.traceLen;
    ManagerManager::finalize();
    CHECK(!pa);
    CHECK(side.store->stats().live == 0 && side.store->stats().slots == 0);
    CHECK(side.w.traceLen == traceBefore);   // onDestroy 없음
    CHECK(side.book.values == 0);
    CHECK(!side.store->add(b));             // finalize 뒤에는 안 붙음
    delete side.store;                      // 목록에서 이미 빠져 두 번 빼지 않음
    CHECK(side.book.magicErr == 0);
    CHECK(gone.book.values == 0);
}

int main() {
    std::printf("unit/softmanager\n");
    const uint64_t seeds[3] = { 0x1234567ull, 0xC0FFEEull, 0xBADC0DE5ull };
    for (int i = 0; i < 3; ++i) {
        compareRun<Reap::SwapPop>(seeds[i], 4000);
        compareRun<Reap::MarkCompact>(seeds[i], 4000);
        compareRun<Reap::MarkOnly>(seeds[i], 4000);
        compareRun<Reap::Compact>(seeds[i], 4000);
        compareRun<Reap::SwapPop>(seeds[i], 4000, true);
        compareRun<Reap::MarkCompact>(seeds[i], 4000, true);
        compareRun<Reap::MarkOnly>(seeds[i], 4000, true);
        compareRun<Reap::Compact>(seeds[i], 4000, true);
    }
    testPeriods();
    testTickBeginEnd();
    testBadOps();
    testPointerAfterDelete();
    testAlignAndPieces();
    testEachDeferred();
    testTrimMarkOnly();
    testFinalize();   // 마지막(ManagerManager::finalize)
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
