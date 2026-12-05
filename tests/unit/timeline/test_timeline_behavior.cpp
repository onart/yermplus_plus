// 타임라인 ↔ 행동 트리(spec-41 TL3, src/scene/yr_timeline_behavior.h) 단위 시험. Updator::update 로 몲, GPU 없음.
// 본 것: ONCE 재생 잎이 끝에서 SUCCESS → 다음 잎, 붙은 순간 = 0(첫 tick 에 0 의 사건), 값 float·클립 bool·사건 세기 칸,
// 컴포넌트 칸 묶기(onEnter), 반복 잎은 RUNNING 유지, 사건 세기 → 감시 중단 → 우선 가지(잎 ABORTED, 클립 칸 false),
// TimelineBoard 거절·타임라인 없이 apply(값 그대로)·unbindAll·하위 타임라인 안의 클립, 엔티티 사망 중 정리, 같은 dt 열 같은 전이·칸 열.
#include "../../../src/scene/yr_timeline_behavior.h"
#include "../../../src/core/yr_update.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

using namespace yr;

static int failures = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { if (!(__VA_ARGS__)) { ++failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static void frame(int ms) { Updator::update(Duration::ms(ms)); }
static bool near(float a, float b) { return a - b < 1e-4f && b - a < 1e-4f; }
static const uint64_t MS = 1000000ull;

// ---------------------------------------------------------------- 타임라인(정적 저장)

/// ONCE 50 ms: 사건 7 @0·@20, 클립 7 [10,30)(사건과 같은 id — 클립 ENTER·EXIT 는 사건 세기에 안 듦), 트랙 0(1 성분) 0 → 1 선형.
static Timeline g_once;
/// REPEAT 40 ms: 사건 9 @25, 클립 4 [0,40).
static Timeline g_loop;
/// REPEAT 30 ms, 아무것도 묶지 않음.
static Timeline g_bare;
/// 2 성분 트랙 하나(bindValue 거절용).
static Timeline g_two;

static BlackboardSlot<float> g_value;
static BlackboardSlot<int32_t> g_count;
static BlackboardSlot<bool> g_clip;
static BlackboardSlot<int32_t> g_otherCount;
static BlackboardSlot<bool> g_otherClip;

struct Pos { float v = -1.0f; };

struct Intro : TimelineLeaf<&g_once> {
    void onEnter(const Entity& e) {
        CHECK(timeline.bind<&Pos::v>(0, e.getComponent<Pos, NEVER>()));
        CHECK(board.bindValue(g_once, 0, g_value));
        board.bindEvent(7, g_count);
        board.bindClip(7, g_clip);
    }
};
struct LoopPlay : TimelineLeaf<&g_loop> {
    void onEnter(const Entity&) {
        board.bindEvent(9, g_count);
        board.bindClip(4, g_clip);
    }
};
struct Bare : TimelineLeaf<&g_bare> {};

/// 끝나지 않는 잎.
struct Idle {
    BehaviorStatus tick(uint64_t, const Entity&) { return BehaviorStatus::RUNNING; }
};

static bool gotHit(const Entity&, const Blackboard& b) { return b.get(g_count) >= 1; }

static const char* activeName(const BehaviorAgent& a) {
    return a.activeLeaf() == BehaviorTree::NONE ? "" : a.tree()->name(a.activeLeaf());
}
static bool eq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static void buildTimelines() {
    {
        TimelineBuilder b(50 * MS, TimelineLoop::ONCE);
        b.event(0, 7);
        b.event(20 * MS, 7);
        b.clip(10 * MS, 30 * MS, 7);
        const uint32_t t = b.track(1, 1);
        const float z[1] = {0}, o[1] = {1};
        b.key(t, 0, z, TimelineInterp::LINEAR);
        b.key(t, 50 * MS, o, TimelineInterp::LINEAR);
        CHECK(b.build(&g_once) == TimelineBuilder::Result::OK);
    }
    {
        TimelineBuilder b(40 * MS, TimelineLoop::REPEAT);
        b.event(25 * MS, 9);
        b.clip(0, 40 * MS, 4);
        CHECK(b.build(&g_loop) == TimelineBuilder::Result::OK);
    }
    {
        TimelineBuilder b(30 * MS, TimelineLoop::REPEAT);
        CHECK(b.build(&g_bare) == TimelineBuilder::Result::OK);
    }
    {
        TimelineBuilder b(10 * MS, TimelineLoop::ONCE);
        const float v[2] = {0, 0};
        b.key(b.track(1, 2), 0, v, TimelineInterp::STEP);
        CHECK(b.build(&g_two) == TimelineBuilder::Result::OK);
    }
}

// ---------------------------------------------------------------- ONCE 잎 → 다음 잎

static void testOnce() {
    BehaviorTreeBuilder b;
    g_value = b.slot<float>("value");
    g_count = b.slot<int32_t>("count");
    g_clip = b.slot<bool>("clip");
    b.sequence();
    b.leaf<Intro>("intro");
    b.leaf<Idle>("idle");
    b.end();
    BehaviorTree tree;
    CHECK(b.build(&tree));

    Entity e;
    auto pos = e.addComponent<Pos, NEVER>();
    auto agent = e.addComponent<BehaviorAgent>();
    agent->start(e, &tree);
    const Blackboard& bb = agent->blackboard();
    CHECK(eq(activeName(*agent), "intro"));
    CHECK(bb.get(g_count) == 0 && near(pos->v, -1.0f));   // onEnter 는 블랙보드·칸에 쓰지 않음

    frame(10);   // play(0 의 사건 7) + 10 ms
    CHECK(bb.get(g_count) == 1 && bb.get(g_clip) && near(bb.get(g_value), 0.2f) && near(pos->v, 0.2f));
    frame(10);   // 20 ms: 사건 7
    CHECK(bb.get(g_count) == 2 && bb.get(g_clip));
    frame(10);   // 30 ms: 클립 나감
    CHECK(bb.get(g_count) == 2 && !bb.get(g_clip) && near(bb.get(g_value), 0.6f));
    frame(10);
    CHECK(eq(activeName(*agent), "intro"));
    frame(10);   // 50 ms: 끝 → SUCCESS → 같은 프레임 BT 패스에서 다음 잎
    CHECK(eq(activeName(*agent), "idle"));
    CHECK(agent->lastTransition().status == BehaviorStatus::SUCCESS);
    CHECK(near(bb.get(g_value), 1.0f) && near(pos->v, 1.0f));
    frame(10);
    CHECK(near(pos->v, 1.0f) && bb.get(g_count) == 2);   // 뗀 뒤로는 쓰지 않음

    // 다시 시작: 잎 상태가 새로 생겨 다시 0 부터(블랙보드는 start 가 0 으로)
    agent->start(e, &tree);
    CHECK(bb.get(g_count) == 0);
    frame(5);
    CHECK(bb.get(g_count) == 1 && near(pos->v, 0.1f));

    e.destroy();
    for (int i = 0; i < 3; ++i) { frame(1); }
}

// ---------------------------------------------------------------- 반복 잎 + 감시 중단

/// 시나리오: 선택{ 순차{ 조건(count ≥ 1, 감시), reacted }, loop }. 사건 9 @25 ms 가 count 를 올려 우선 가지로.
static uint64_t runWake(const int* dts, int n, bool checks) {
    BehaviorTreeBuilder b;
    g_count = b.slot<int32_t>("count");
    g_clip = b.slot<bool>("clip");
    b.selector();
    b.sequence();
    b.condition(&gotHit, "hit?", g_count);
    b.leaf<Idle>("reacted");
    b.end();
    b.leaf<LoopPlay>("loop");
    b.end();
    BehaviorTree tree;
    CHECK(b.build(&tree));

    Entity e;
    auto agent = e.addComponent<BehaviorAgent>();
    agent->start(e, &tree);
    const Blackboard& bb = agent->blackboard();
    uint64_t h = 1469598103934665603ull;
    uint64_t elapsed = 0;
    for (int i = 0; i < n; ++i) {
        frame(dts[i]);
        elapsed += uint64_t(dts[i]);
        const uint64_t word = uint64_t(agent->activeLeaf()) * 1000003ull + uint64_t(bb.get(g_count)) * 31ull + (bb.get(g_clip) ? 7u : 0u)
                              + uint64_t(agent->transitionCount()) * 131ull;
        h = (h ^ word) * 1099511628211ull;
        if (checks) {
            if (elapsed < 25) {
                CHECK(eq(activeName(*agent), "loop") && bb.get(g_clip) && bb.get(g_count) == 0);
            } else {
                CHECK(eq(activeName(*agent), "reacted"));
                CHECK(bb.get(g_count) == 1 && !bb.get(g_clip));   // 뗄 때 클립 칸 false
            }
        }
    }
    if (checks) {
        CHECK(agent->lastTransition().status == BehaviorStatus::ABORTED);
        CHECK(agent->result() == BehaviorStatus::RUNNING);
    }
    e.destroy();
    for (int i = 0; i < 3; ++i) { frame(1); }
    return h;
}

static void testWake() {
    const int a[6] = {10, 10, 10, 10, 10, 10};
    runWake(a, 6, true);
    const int c[9] = {7, 3, 11, 2, 1, 9, 13, 5, 6};
    const uint64_t h1 = runWake(c, 9, true);
    const uint64_t h2 = runWake(c, 9, true);
    CHECK(h1 == h2);
}

static void testRepeatRuns() {
    BehaviorTreeBuilder b;
    b.leaf<Bare>("bare");
    BehaviorTree tree;
    CHECK(b.build(&tree));
    Entity e;
    auto agent = e.addComponent<BehaviorAgent>();
    agent->start(e, &tree);
    for (int i = 0; i < 20; ++i) { frame(16); }   // 320 ms = 열 바퀴 넘게
    CHECK(eq(activeName(*agent), "bare") && agent->result() == BehaviorStatus::RUNNING && agent->transitionCount() == 1);
    // 잎이 붙은 채 엔티티가 죽음: onExit 가 블랙보드를 찾다 넘어지지 않음
    e.destroy();
    for (int i = 0; i < 3; ++i) { frame(1); }
}

// ---------------------------------------------------------------- TimelineBoard 단독

static void testBoard() {
    BehaviorTreeBuilder b;
    g_value = b.slot<float>("value");
    g_count = b.slot<int32_t>("count");
    g_clip = b.slot<bool>("clip");
    g_otherCount = b.slot<int32_t>("otherCount");
    g_otherClip = b.slot<bool>("otherClip");
    b.leaf<Idle>("idle");
    BehaviorTree tree;
    CHECK(b.build(&tree));
    Entity e;
    auto agent = e.addComponent<BehaviorAgent>();
    agent->start(e, &tree);
    Blackboard& bb = agent->blackboard();

    TimelineBoard board;
    CHECK(!board.bindValue(g_two, 0, g_value));    // 2 성분
    CHECK(!board.bindValue(g_once, 1, g_value));   // 없는 slot
    CHECK(board.bindValue(g_once, 0, g_value));
    board.bindEvent(7, g_count);
    board.bindEvent(7, g_count);                   // 같은 사건을 두 번 묶으면 두 번 셈
    board.bindClip(7, g_clip);
    board.bindEvent(99, g_otherCount);             // 없는 id: 세지 않음
    board.bindClip(99, g_otherClip);
    CHECK(board.bindingCount() == 6);

    TimelinePlayer none;                           // 타임라인 없음: 값 그대로·클립 false·사건 없음
    bb.set(g_clip, true);
    bb.set(g_value, 5.0f);
    board.apply(none, bb);
    CHECK(!bb.get(g_clip) && bb.get(g_count) == 0 && near(bb.get(g_value), 5.0f));

    TimelinePlayer p;
    p.setTimeline(&g_once);
    p.play();
    p.seek(15 * MS, true);                         // 사건 없음(0 은 play 가 냄), 클립 안
    board.apply(p, bb);
    CHECK(bb.get(g_clip) && bb.get(g_count) == 0 && near(bb.get(g_value), 0.3f));
    p.update(10 * MS);                             // 25 ms: 사건 7 → 묶기 둘 = +2
    board.apply(p, bb);
    CHECK(bb.get(g_count) == 2 && bb.get(g_otherCount) == 0 && !bb.get(g_otherClip));
    board.clear(bb);
    CHECK(!bb.get(g_clip));
    board.unbindAll();
    CHECK(board.bindingCount() == 0);
    p.update(30 * MS);
    board.apply(p, bb);
    CHECK(bb.get(g_count) == 2 && near(bb.get(g_value), 0.5f));   // 묶기 없음: 25 ms 값 그대로

    {
        // 하위 타임라인 안의 클립: 부모 클립 1 [10,30) 이 하위(클립 5 [5,15))를 재생 — 하위 시각 5~15 = 부모 15~25 에서 true
        TimelineBuilder sb(20 * MS, TimelineLoop::ONCE);
        sb.clip(5 * MS, 15 * MS, 5);
        Timeline sub;
        CHECK(sb.build(&sub) == TimelineBuilder::Result::OK);
        TimelineBuilder pb(40 * MS, TimelineLoop::ONCE);
        pb.clip(10 * MS, 30 * MS, 1, &sub);
        Timeline parent;
        CHECK(pb.build(&parent) == TimelineBuilder::Result::OK);
        TimelineBoard nested;
        nested.bindClip(5, g_otherClip);
        TimelinePlayer q;
        q.setTimeline(&parent);
        q.play();
        q.update(12 * MS);
        nested.apply(q, bb);
        CHECK(!bb.get(g_otherClip));
        q.update(8 * MS);
        nested.apply(q, bb);
        CHECK(bb.get(g_otherClip));
        q.update(10 * MS);
        nested.apply(q, bb);
        CHECK(!bb.get(g_otherClip));
    }

    e.destroy();
    for (int i = 0; i < 3; ++i) { frame(1); }
}

int main() {
    buildTimelines();
    testOnce();
    testWake();
    testRepeatRuns();
    testBoard();
    if (failures == 0) { std::printf("timeline behavior: all passed\n"); }
    return failures == 0 ? 0 : 1;
}
