// 행동 트리(spec-40 W1, src/core/yr_behavior.cpp) CPU 단위 시험과 측정. GPU 없음, Updator::update 로 몲.
//   test_behavior          순차·선택·조건의 SUCCESS·FAILURE·RUNNING 전파, 빈 합성, 진입 즉시·tick 은 다음 프레임, 같은 잎 타입 다시 들어가기,
//                          감시 중단 두 꼴(지키는 조건·우선 가지)과 onExit(ABORTED), 감시 안 하는 칸·같은 값 쓰기, stop·start 다시,
//                          BehaviorAgent 떼기·엔티티 사망 중 정리, 고정 스텝 잎, 블랙보드 네 타입, 경로 질의, 빌더 거절, 같은 dt 열 같은 전이 열
//   test_behavior bench    엔티티 1만·10만 × 잎 타입 4 의 tick·전이 비용, 엔티티마다 가상 호출 잎(이 파일 안의 기준)과 비교
// 알림(YR_DEBUG_ALERT)은 디버그 빌드에서 창이 없으면 로그만 남기고 계속하므로 debugAlertCount 로 셉니다.

#include "yr_behavior.h"
#include "yr_log.h"
#include "yr_time.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using yr::BehaviorAgent;
using yr::BehaviorStatus;
using yr::BehaviorTree;
using yr::BehaviorTreeBuilder;
using yr::Blackboard;
using yr::BlackboardSlot;
using yr::Duration;
using yr::Entity;
using yr::Pointer;
using yr::Updator;

static long g_checks = 0;
static long g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static constexpr uint32_t NONE = BehaviorTree::NONE;
static void frame(int ms = 16) { Updator::update(Duration::ms(ms)); }

// ---------------------------------------------------------------- 시험 잎(훅마다 기록)

static std::string g_log;
static const char* statusName(BehaviorStatus s) {
    if (s == BehaviorStatus::RUNNING) { return "R"; }
    if (s == BehaviorStatus::SUCCESS) { return "S"; }
    if (s == BehaviorStatus::FAILURE) { return "F"; }
    if (s == BehaviorStatus::ABORTED) { return "A"; }
    return "?";
}

/// K 번째 tick 에 결과 R 을 냄(K = 0 이면 끝나지 않음). 이름 N 으로 기록.
template<char N, BehaviorStatus R, int K>
struct Fixed {
    int ticks = 0;
    BehaviorStatus tick(uint64_t, const Entity&) {
        ++ticks;
        g_log += 't'; g_log += N;
        return (K != 0 && ticks >= K) ? R : BehaviorStatus::RUNNING;
    }
    void onEnter(const Entity&) { g_log += '+'; g_log += N; }
    void onExit(const Entity&, BehaviorStatus s) { g_log += '-'; g_log += N; g_log += statusName(s); }
};
using OkA = Fixed<'a', BehaviorStatus::SUCCESS, 1>;
using OkB = Fixed<'b', BehaviorStatus::SUCCESS, 1>;
using FailC = Fixed<'c', BehaviorStatus::FAILURE, 1>;
using LoopD = Fixed<'d', BehaviorStatus::RUNNING, 0>;
using LoopE = Fixed<'e', BehaviorStatus::RUNNING, 0>;

/// 시험 최소 잎(spec-40 축 7): N ns 기다리기. 기다릴 시간은 블랙보드 칸 g_waitSlot 에서 진입 때 읽음.
static BlackboardSlot<int32_t> g_waitSlot;
struct Wait {
    uint64_t left = 0;
    void onEnter(const Entity& e) { left = uint64_t(e.getComponent<BehaviorAgent>()->blackboard().get(g_waitSlot)) * 1000000ull; }
    BehaviorStatus tick(uint64_t dtNs, const Entity&) {
        if (dtNs >= left) { left = 0; return BehaviorStatus::SUCCESS; }
        left -= dtNs;
        return BehaviorStatus::RUNNING;
    }
};

/// 고정 스텝 잎: 받은 dt 를 기록.
static uint64_t g_stepDt = 0;
static int g_stepTicks = 0;
struct Step {
    BehaviorStatus tick(uint64_t dtNs, const Entity&) { g_stepDt = dtNs; ++g_stepTicks; return BehaviorStatus::RUNNING; }
};

static bool alwaysTrue(const Entity&, const Blackboard&) { return true; }
static bool alwaysFalse(const Entity&, const Blackboard&) { return false; }
static BlackboardSlot<bool> g_seen;
static BlackboardSlot<int32_t> g_hp;
static BlackboardSlot<float> g_unwatched;
static Entity g_notifyTarget = nullptr;
static bool isSeen(const Entity&, const Blackboard& b) { return b.get(g_seen); }
static bool hpPositive(const Entity&, const Blackboard& b) { return b.get(g_hp) > 0; }

static Pointer<BehaviorAgent> startOn(const Entity& e, const BehaviorTree* t) {
    Pointer<BehaviorAgent> a = e.addComponent<BehaviorAgent>();
    a->start(e, t);
    return a;
}

// ---------------------------------------------------------------- 전파

static void testSequence() {
    BehaviorTreeBuilder b;
    b.sequence("root");
    b.leaf<OkA>("a1");
    b.leaf<OkA>("a2");   // 같은 잎 타입 다시 들어가기
    b.leaf<OkB>("b");
    b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    CHECK(t.nodeCount() == 4);
    g_log.clear();
    Entity e;
    Pointer<BehaviorAgent> a = startOn(e, &t);
    CHECK(g_log == "+a");                       // 진입은 start 자리에서 바로
    CHECK(a->activeLeaf() == 1);
    CHECK(a->result() == BehaviorStatus::RUNNING);
    CHECK(a->transitionCount() == 1);
    CHECK(a->lastTransition().from == NONE && a->lastTransition().to == 1);
    frame();
    CHECK(g_log == "+ata-aS+a");                // 끝남 → 같은 프레임의 BT 패스가 다음 잎을 붙임, tick 은 아직 없음
    CHECK(a->activeLeaf() == 2);
    CHECK(e.getComponent<yr::BehaviorLeaf<OkA>>()->state.ticks == 0);
    frame();
    CHECK(g_log == "+ata-aS+ata-aS+b");
    frame();
    CHECK(g_log == "+ata-aS+ata-aS+btb-bS");
    CHECK(a->activeLeaf() == NONE);
    CHECK(a->result() == BehaviorStatus::SUCCESS);
    CHECK(a->transitionCount() == 4);
    CHECK(a->lastTransition().from == 3 && a->lastTransition().to == NONE && a->lastTransition().status == BehaviorStatus::SUCCESS);
    CHECK(!e.getComponent<yr::BehaviorLeaf<OkB>>());
    frame();
    CHECK(g_log == "+ata-aS+ata-aS+btb-bS");   // 끝난 트리는 멈춤
    e.destroy();
    frame();
}

static void testSequenceFailSelector() {
    BehaviorTreeBuilder b;
    b.sequence();
    b.leaf<FailC>();
    b.leaf<OkA>();
    b.end();
    BehaviorTree seqFail;
    CHECK(b.build(&seqFail));

    b.selector();
    b.leaf<FailC>();
    b.leaf<OkA>();
    b.leaf<OkB>();
    b.end();
    BehaviorTree sel;
    CHECK(b.build(&sel));

    g_log.clear();
    Entity e1;
    Pointer<BehaviorAgent> a1 = startOn(e1, &seqFail);
    frame();
    CHECK(g_log == "+ctc-cF");
    CHECK(a1->result() == BehaviorStatus::FAILURE);

    g_log.clear();
    Entity e2;
    Pointer<BehaviorAgent> a2 = startOn(e2, &sel);
    frame();
    frame();
    CHECK(g_log == "+ctc-cF+ata-aS");          // 선택: 실패 다음 가지, 성공에서 멈춤(b 는 안 들어감)
    CHECK(a2->result() == BehaviorStatus::SUCCESS);
    e1.destroy();
    e2.destroy();
    frame();
}

static void testConditionsAndEmpty() {
    BehaviorTreeBuilder b;
    b.selector();
      b.sequence();
        b.condition(&alwaysFalse, "no");
        b.leaf<OkA>();
      b.end();
      b.sequence();
        b.condition(&alwaysTrue, "yes");
        b.leaf<LoopD>();
      b.end();
    b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    g_log.clear();
    Entity e;
    Pointer<BehaviorAgent> a = startOn(e, &t);
    CHECK(g_log == "+d");
    CHECK(a->activeLeaf() == 6);
    // 경로 질의: 잎 → 순차 → 선택(뿌리)
    CHECK(t.parent(6) == 4 && t.parent(4) == 0 && t.parent(0) == NONE);
    CHECK(t.kind(5) == BehaviorTree::Kind::CONDITION && std::strcmp(t.name(5), "yes") == 0);
    CHECK(t.kind(0) == BehaviorTree::Kind::SELECTOR && t.name(0) == nullptr);
    for (int i = 0; i < 5; ++i) { frame(); }
    CHECK(g_log == "+dtdtdtdtdtd");             // RUNNING 은 그대로 이어 감
    CHECK(a->result() == BehaviorStatus::RUNNING);
    CHECK(a->transitionCount() == 1);
    e.destroy();
    frame();
    CHECK(g_log == "+dtdtdtdtdtdtd-dA");        // 엔티티 사망 → 그 프레임 tick 은 한 번 더(Manager 규칙: 수거 전), 수거 때 onExit(ABORTED) 한 번

    // 빈 순차는 성공, 빈 선택은 실패, 조건만인 트리
    b.sequence(); b.end();
    BehaviorTree emptySeq;
    CHECK(b.build(&emptySeq));
    b.selector(); b.end();
    BehaviorTree emptySel;
    CHECK(b.build(&emptySel));
    b.condition(&alwaysFalse, "only");
    BehaviorTree condOnly;
    CHECK(b.build(&condOnly));
    Entity e2;
    Pointer<BehaviorAgent> a2 = startOn(e2, &emptySeq);
    CHECK(a2->result() == BehaviorStatus::SUCCESS && a2->activeLeaf() == NONE && a2->transitionCount() == 1);
    a2->start(e2, &emptySel);
    CHECK(a2->result() == BehaviorStatus::FAILURE && a2->transitionCount() == 2);
    a2->start(e2, &condOnly);
    CHECK(a2->result() == BehaviorStatus::FAILURE);
    e2.destroy();
    frame();
}

// ---------------------------------------------------------------- 감시 중단

static void testWatchAbort() {
    BehaviorTreeBuilder b;
    g_seen = b.slot<bool>("seen");
    g_hp = b.slot<int32_t>("hp");
    g_unwatched = b.slot<float>("unwatched");
    b.selector("root");                          // 0
      b.sequence("chase?");                      // 1
        b.condition(&isSeen, "seen", g_seen);    // 2
        b.leaf<LoopD>("chase");                  // 3
      b.end();
      b.sequence("patrol?");                     // 4
        b.condition(&hpPositive, "hp", g_hp);    // 5
        b.leaf<LoopE>("patrol");                 // 6
      b.end();
    b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    CHECK(t.wordSlotCount() == 3 && t.entitySlotCount() == 0);

    g_log.clear();
    Entity e;
    Pointer<BehaviorAgent> a = startOn(e, &t);
    CHECK(a->result() == BehaviorStatus::FAILURE);   // hp 0 이라 둘 다 실패
    a->blackboard().set(g_hp, 10);
    frame();
    CHECK(a->result() == BehaviorStatus::FAILURE);   // 끝난 트리는 감시로 다시 서지 않음(start 만)
    a->start(e, &t);
    CHECK(a->activeLeaf() == NONE);                   // start 는 블랙보드를 0 으로
    a->blackboard().set(g_hp, 10);
    a->start(e, &t);
    CHECK(a->activeLeaf() == NONE);
    CHECK(g_log == "");

    // start 뒤 블랙보드를 채우고 다시 걷게: 우선 가지가 아닌 루트 실패 → 새로 시작
    BehaviorTreeBuilder b2;
    BlackboardSlot<bool> seen2 = b2.slot<bool>("seen");
    BlackboardSlot<int32_t> hp2 = b2.slot<int32_t>("hp");
    (void)hp2;
    b2.selector();
      b2.sequence();
        b2.condition(&isSeen, "seen", seen2);
        b2.leaf<LoopD>();
      b2.end();
      b2.leaf<LoopE>();
    b2.end();
    BehaviorTree t2;
    CHECK(b2.build(&t2));
    g_seen = seen2;
    a->start(e, &t2);
    CHECK(g_log == "+e");
    frame();
    CHECK(g_log == "+ete");
    // 우선 가지: seen 이 참이 됨 → 다음 프레임 패스에서 patrol(e) ABORTED, chase(d) 들어감
    a->blackboard().set(seen2, true);
    CHECK(g_log == "+ete");                      // 쓰기는 패스에 올리기만
    frame();
    CHECK(g_log == "+etete-eA+d");
    CHECK(a->activeLeaf() == 3);
    CHECK(a->lastTransition().from == 4 && a->lastTransition().to == 3 && a->lastTransition().status == BehaviorStatus::ABORTED);
    CHECK(!e.getComponent<yr::BehaviorLeaf<LoopE>>());
    // 같은 값 쓰기는 아무 일 없음
    const uint32_t n = a->transitionCount();
    a->blackboard().set(seen2, true);
    frame();
    CHECK(a->transitionCount() == n);
    // 지키는 조건: seen 이 거짓이 됨 → chase ABORTED, 순차 실패 → 선택 다음 가지 patrol
    a->blackboard().set(seen2, false);
    frame();
    CHECK(g_log == "+etete-eA+dtdtd-dA+e");
    CHECK(a->activeLeaf() == 4);
    CHECK(a->result() == BehaviorStatus::RUNNING);
    e.destroy();
    frame();

    // 감시 안 하는 칸은 다시 보지 않음(조건이 칸을 읽어도 감시를 주지 않았으면)
    BehaviorTreeBuilder b3;
    BlackboardSlot<bool> s3 = b3.slot<bool>("seen");
    b3.selector();
      b3.sequence();
        b3.condition(&isSeen, "seen-not-watched");
        b3.leaf<LoopD>();
      b3.end();
      b3.leaf<LoopE>();
    b3.end();
    BehaviorTree t3;
    CHECK(b3.build(&t3));
    g_seen = s3;
    g_log.clear();
    Entity e3;
    Pointer<BehaviorAgent> a3 = startOn(e3, &t3);
    a3->blackboard().set(s3, true);
    frame();
    CHECK(g_log == "+ete");
    CHECK(a3->activeLeaf() == 4);
    e3.destroy();
    frame();

    // 패스 도중 새로 오른 엔티티도 같은 패스에서: A 의 잎 진입이 B 의 감시 칸을 씀 → B 는 같은 프레임에 우선 가지로
    struct Notify {
        BehaviorStatus tick(uint64_t, const Entity&) { return BehaviorStatus::RUNNING; }
        void onEnter(const Entity&) { g_notifyTarget.getComponent<BehaviorAgent>()->blackboard().set(g_seen, true); }
    };
    BehaviorTreeBuilder b4;
    b4.sequence();
    b4.leaf<OkA>();
    b4.leaf<Notify>();
    b4.end();
    BehaviorTree t4;
    CHECK(b4.build(&t4));
    g_seen = seen2;
    Entity eb;
    Pointer<BehaviorAgent> ab = startOn(eb, &t2);      // B: patrol(e) 에서 시작
    g_notifyTarget = eb;
    Entity ea;
    startOn(ea, &t4);                                   // A: OkA → Notify
    frame();
    CHECK(ab->activeLeaf() == 3);                       // 같은 프레임에 chase
    g_notifyTarget = nullptr;
    ea.destroy();
    eb.destroy();
    frame();
}

// ---------------------------------------------------------------- stop·start·떼기

static void testStopRestartRemove() {
    BehaviorTreeBuilder b;
    b.sequence();
    b.leaf<LoopD>();
    b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    g_log.clear();
    Entity e;
    Pointer<BehaviorAgent> a = startOn(e, &t);
    frame();
    a->stop();
    CHECK(g_log == "+dtd-dA");
    CHECK(a->result() == BehaviorStatus::ABORTED && a->activeLeaf() == NONE);
    CHECK(a->lastTransition().from == 1 && a->lastTransition().to == NONE);
    CHECK(!e.getComponent<yr::BehaviorLeaf<LoopD>>());
    frame();
    CHECK(g_log == "+dtd-dA");
    a->start(e, &t);
    frame();
    a->start(e, &t);                             // 도는 중 다시 시작 → 앞 잎 ABORTED
    CHECK(g_log == "+dtd-dA+dtd-dA+d");
    CHECK(a->lastTransition().from == 1 && a->lastTransition().to == 1 && a->lastTransition().status == BehaviorStatus::ABORTED);
    frame();
    CHECK(e.getComponent<yr::BehaviorLeaf<LoopD>>()->state.ticks == 1);   // 새 잎(앞 것의 셈을 잇지 않음)
    e.removeComponent<BehaviorAgent>();          // 엔티티는 산 채 떼면 잎도 ABORTED 로
    CHECK(g_log == "+dtd-dA+dtd-dA+dtd-dA");
    CHECK(!e.getComponent<yr::BehaviorLeaf<LoopD>>());
    frame();
    e.destroy();
    frame();
}

// ---------------------------------------------------------------- 고정 스텝·블랙보드·최소 잎

static void testStepBlackboardWait() {
    BehaviorTreeBuilder b;
    b.sequence();
    b.leaf<Step, 10>();
    b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    Entity e;
    g_stepTicks = 0;
    startOn(e, &t);
    frame(35);                                   // 10ms 고정 스텝: 3 번
    CHECK(g_stepTicks == 3 && g_stepDt == 10000000ull);
    e.destroy();
    frame();

    BehaviorTreeBuilder b2;
    BlackboardSlot<bool> sb = b2.slot<bool>("b");
    BlackboardSlot<int32_t> si = b2.slot<int32_t>("i");
    BlackboardSlot<float> sf = b2.slot<float>("f");
    BlackboardSlot<Entity> se = b2.slot<Entity>("e");
    g_waitSlot = b2.slot<int32_t>("wait-ms");
    b2.sequence();
    b2.leaf<Wait>("wait");
    b2.leaf<OkA>();
    b2.end();
    BehaviorTree t2;
    CHECK(b2.build(&t2));
    CHECK(t2.wordSlotCount() == 4 && t2.entitySlotCount() == 1);
    Entity e2;
    Entity other;
    Pointer<BehaviorAgent> a = e2.addComponent<BehaviorAgent>();
    a->start(e2, &t2);                           // wait 0ms 로 들어감
    Blackboard& bb = a->blackboard();
    CHECK(bb.get(sb) == false && bb.get(si) == 0 && bb.get(sf) == 0.0f && !bb.get(se));
    bb.set(sb, true);
    bb.set(si, -7);
    bb.set(sf, 2.5f);
    bb.set(se, other);
    CHECK(bb.get(sb) == true && bb.get(si) == -7 && bb.get(sf) == 2.5f && bb.get(se) == other);
    bb.set(g_waitSlot, 40);
    a->start(e2, &t2);                           // 다시 시작하면 칸은 0 — wait 0ms
    CHECK(bb.get(si) == 0 && !bb.get(se));
    g_log.clear();
    frame();
    CHECK(a->activeLeaf() == 2);                 // 0ms 기다림은 첫 tick 에 끝
    e2.destroy();
    other.destroy();
    frame();

    // 최소 잎: 진입 때 칸을 읽도록 앞에 칸을 쓰는 잎을 둠
    struct SetWait {
        BehaviorStatus tick(uint64_t, const Entity&) { return BehaviorStatus::SUCCESS; }
        void onEnter(const Entity& e) { e.getComponent<BehaviorAgent>()->blackboard().set(g_waitSlot, 40); }
    };
    BehaviorTreeBuilder b3;
    g_waitSlot = b3.slot<int32_t>("wait-ms");
    b3.sequence();
    b3.leaf<SetWait>();
    b3.leaf<Wait>();
    b3.leaf<OkB>();
    b3.end();
    BehaviorTree t3;
    CHECK(b3.build(&t3));
    g_log.clear();
    Entity e3;
    Pointer<BehaviorAgent> a3 = startOn(e3, &t3);
    frame(16);                                   // SetWait 끝 → Wait(40ms) 들어감
    CHECK(a3->activeLeaf() == 2);
    frame(16); frame(16);                        // 32ms
    CHECK(a3->activeLeaf() == 2);
    frame(16);                                   // 48ms ≥ 40 → 끝 → b
    CHECK(a3->activeLeaf() == 3);
    e3.destroy();
    frame();
}

// ---------------------------------------------------------------- 빌더 거절

static void testBuilderRejects() {
    BehaviorTree t;
    BehaviorTreeBuilder b;
    CHECK(!b.build(&t));                          // 빈 트리
    b.sequence();
    CHECK(!b.build(&t));                          // 안 닫음
    b.end();
    CHECK(!b.build(&t));                          // 연 것 없이 닫음(빌더는 앞 실패 뒤 빈 것)
    b.sequence(); b.end(); b.end();
    CHECK(!b.build(&t));                          // 넘치게 닫음
    b.leaf<OkA>(); b.leaf<OkB>();
    CHECK(!b.build(&t));                          // 뿌리 둘
    b.sequence(); b.end(); b.selector(); b.end();
    CHECK(!b.build(&t));                          // 뿌리 둘(합성)
    b.condition(nullptr, "null");
    CHECK(!b.build(&t));                          // 빈 조건 함수
    BehaviorTreeBuilder other;
    other.slot<bool>("x");
    BlackboardSlot<bool> foreign = other.slot<bool>("z");   // 번호 1 = b 의 칸 수(경계)
    BlackboardSlot<Entity> foreignE = other.slot<Entity>("w");
    b.slot<bool>("only");
    b.condition(&alwaysTrue, "bad", foreign);
    CHECK(!b.build(&t));                          // 없는 감시 칸
    b.condition(&alwaysTrue, "badE", foreignE);
    CHECK(!b.build(&t));
    for (uint32_t i = 0; i < BehaviorTree::MAX_DEPTH; ++i) { b.sequence(); }
    for (uint32_t i = 0; i < BehaviorTree::MAX_DEPTH; ++i) { b.end(); }
    CHECK(b.build(&t));                           // 깊이 한도까지는 됨
    for (uint32_t i = 0; i < BehaviorTree::MAX_DEPTH; ++i) { b.sequence(); }
    b.leaf<OkA>();                                // 한 겹 더
    for (uint32_t i = 0; i < BehaviorTree::MAX_DEPTH; ++i) { b.end(); }
    CHECK(!b.build(&t));
    for (uint32_t i = 0; i < BehaviorTree::MAX_DEPTH - 1; ++i) { b.sequence(); }
    b.leaf<OkA>();                                // 잎이 64 겹째
    for (uint32_t i = 0; i < BehaviorTree::MAX_DEPTH - 1; ++i) { b.end(); }
    CHECK(b.build(&t));
    b.leaf<OkA>();
    CHECK(b.build(&t));                           // 실패 뒤에도 빌더를 다시 씀
    CHECK(t.nodeCount() == 1);
}

// ---------------------------------------------------------------- 결정성

struct Hash { uint64_t h = 1469598103934665603ull; void add(uint64_t v) { for (int i = 0; i < 8; ++i) { h ^= (v >> (8 * i)) & 0xff; h *= 1099511628211ull; } } };

static uint64_t runDeterminism() {
    BehaviorTreeBuilder b;
    g_waitSlot = b.slot<int32_t>("wait-ms");
    BlackboardSlot<bool> seen = b.slot<bool>("seen");
    g_seen = seen;
    b.selector();
      b.sequence();
        b.condition(&isSeen, "seen", seen);
        b.leaf<Wait>();
        b.leaf<FailC>();
      b.end();
      b.sequence();
        b.leaf<Wait>();
        b.leaf<OkA>();
        b.leaf<Wait>();
      b.end();
    b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    static const int dts[] = { 16, 17, 33, 1, 16, 50, 16, 16, 8, 16 };
    Entity es[64];
    uint32_t seenCount[64] = {};
    for (int i = 0; i < 64; ++i) {
        Pointer<BehaviorAgent> a = es[i].addComponent<BehaviorAgent>();
        a->start(es[i], &t);
    }
    Hash h;
    for (int f = 0; f < 120; ++f) {
        for (int i = 0; i < 64; ++i) {
            Pointer<BehaviorAgent> a = es[i].getComponent<BehaviorAgent>();
            if ((f * 7 + i * 3) % 11 == 0) { a->blackboard().set(seen, ((f + i) & 1) != 0); }
            if ((f + i) % 13 == 0) { a->blackboard().set(g_waitSlot, (f * 5 + i) % 60); }
            if (a->result() != BehaviorStatus::RUNNING) { a->start(es[i], &t); }
        }
        frame(dts[f % 10]);
        for (int i = 0; i < 64; ++i) {
            Pointer<BehaviorAgent> a = es[i].getComponent<BehaviorAgent>();
            if (a->transitionCount() != seenCount[i]) {
                seenCount[i] = a->transitionCount();
                h.add(uint64_t(i) | (uint64_t(a->lastTransition().from) << 8) | (uint64_t(a->lastTransition().to) << 24) | (uint64_t(a->lastTransition().status) << 40));
            }
        }
    }
    for (int i = 0; i < 64; ++i) { es[i].destroy(); }
    frame();
    return h.h;
}

static void testDeterminism() {
    g_log.clear();
    const uint64_t h1 = runDeterminism();
    const std::string log1 = g_log;
    g_log.clear();
    const uint64_t h2 = runDeterminism();
    CHECK(h1 == h2);
    CHECK(log1 == g_log);
    CHECK(log1.size() > 100);
    std::printf("determinism hash 0x%016llx, log %zu\n", (unsigned long long)h1, log1.size());
}

// ---------------------------------------------------------------- 측정

static volatile uint64_t g_sink = 0;
template<int K> struct Work {   // 잎 타입 넷. 일은 작게(셈 하나 + 비교)
    uint32_t n = 0;
    BehaviorStatus tick(uint64_t dt, const Entity&) { n += uint32_t(dt >> 20) + K; return BehaviorStatus::RUNNING; }
};
template<int K> struct Done {   // 첫 tick 에 끝남(전이 비용)
    BehaviorStatus tick(uint64_t dt, const Entity&) { g_sink += dt + K; return BehaviorStatus::SUCCESS; }
};

// 기준: 엔티티마다 잎 객체 하나를 가리키고 가상 호출(흔한 OOP 꼴). 같은 Manager 순회 위.
struct VLeaf { virtual ~VLeaf() {} virtual BehaviorStatus tick(uint64_t dt) = 0; };
template<int K> struct VWork final : VLeaf { uint32_t n = 0; BehaviorStatus tick(uint64_t dt) override { n += uint32_t(dt >> 20) + K; return BehaviorStatus::RUNNING; } };
template<int K> struct VDone final : VLeaf { BehaviorStatus tick(uint64_t dt) override { g_sink += dt + K; return BehaviorStatus::SUCCESS; } };
struct VAgent {
    VLeaf* leaves[4] = {};   // 전이는 미리 만든 다음 잎으로 바꾸기만(기준에 유리하게)
    uint32_t cur = 0;
    VAgent() = default;
    VAgent(VAgent&& o) noexcept : cur(o.cur) { for (int i = 0; i < 4; ++i) { leaves[i] = o.leaves[i]; o.leaves[i] = nullptr; } }
    VAgent& operator=(VAgent&& o) noexcept { for (int i = 0; i < 4; ++i) { VLeaf* t = leaves[i]; leaves[i] = o.leaves[i]; o.leaves[i] = t; } cur = o.cur; return *this; }
    ~VAgent() { for (int i = 0; i < 4; ++i) { delete leaves[i]; } }
    void update(size_t dt, const Entity&) {
        if (leaves[cur]->tick(uint64_t(dt)) != BehaviorStatus::RUNNING) { cur = (cur + 1) & 3; }
    }
};

static double msSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

static void bench(uint32_t count) {
    const int FRAMES = 60;
    // ① tick: 엔티티 i 는 잎 타입 i % 4 에 머묾(타입이 섞인 순서로 붙음)
    BehaviorTree trees[4];
    {
        BehaviorTreeBuilder b;
        b.leaf<Work<0>>(); b.build(&trees[0]);
        b.leaf<Work<1>>(); b.build(&trees[1]);
        b.leaf<Work<2>>(); b.build(&trees[2]);
        b.leaf<Work<3>>(); b.build(&trees[3]);
    }
    double bt = 0.0, vt = 0.0;
    {
        Entity* es = new Entity[count];
        for (uint32_t i = 0; i < count; ++i) { es[i].addComponent<BehaviorAgent>()->start(es[i], &trees[i % 4]); }
        frame();
        const auto t0 = std::chrono::steady_clock::now();
        for (int f = 0; f < FRAMES; ++f) { frame(); }
        bt = msSince(t0) / FRAMES;
        for (uint32_t i = 0; i < count; ++i) { es[i].destroy(); }
        frame();
        delete[] es;
    }
    {
        Entity* es = new Entity[count];
        for (uint32_t i = 0; i < count; ++i) {
            Pointer<VAgent> a = es[i].addComponent<VAgent>();
            const uint32_t k = i % 4;
            a->leaves[0] = k == 0 ? static_cast<VLeaf*>(new VWork<0>) : k == 1 ? static_cast<VLeaf*>(new VWork<1>) : k == 2 ? static_cast<VLeaf*>(new VWork<2>) : static_cast<VLeaf*>(new VWork<3>);
        }
        frame();
        const auto t0 = std::chrono::steady_clock::now();
        for (int f = 0; f < FRAMES; ++f) { frame(); }
        vt = msSince(t0) / FRAMES;
        for (uint32_t i = 0; i < count; ++i) { es[i].destroy(); }
        frame();
        delete[] es;
    }
    std::printf("tick       N=%6u  BT %8.3f ms/frame (%6.2f ns/entity)   virtual %8.3f ms/frame (%6.2f ns/entity)   BT/virtual %.2f\n",
                count, bt, bt * 1e6 / count, vt, vt * 1e6 / count, bt / vt);

    // ② 전이: 순차 [Done0, Done1, Done2, Done3] × 16 — 엔티티마다 프레임당 전이 하나
    {
        BehaviorTreeBuilder b;
        b.sequence();
        for (int r = 0; r < 16; ++r) { b.leaf<Done<0>>(); b.leaf<Done<1>>(); b.leaf<Done<2>>(); b.leaf<Done<3>>(); }
        b.end();
        BehaviorTree t;
        b.build(&t);
        Entity* es = new Entity[count];
        for (uint32_t i = 0; i < count; ++i) { es[i].addComponent<BehaviorAgent>()->start(es[i], &t); }
        frame();
        const auto t0 = std::chrono::steady_clock::now();
        for (int f = 0; f < FRAMES; ++f) { frame(); }
        bt = msSince(t0) / FRAMES;
        for (uint32_t i = 0; i < count; ++i) { es[i].destroy(); }
        frame();
        delete[] es;
    }
    {
        Entity* es = new Entity[count];
        for (uint32_t i = 0; i < count; ++i) {
            Pointer<VAgent> a = es[i].addComponent<VAgent>();
            a->leaves[0] = new VDone<0>; a->leaves[1] = new VDone<1>; a->leaves[2] = new VDone<2>; a->leaves[3] = new VDone<3>;
        }
        frame();
        const auto t0 = std::chrono::steady_clock::now();
        for (int f = 0; f < FRAMES; ++f) { frame(); }
        vt = msSince(t0) / FRAMES;
        for (uint32_t i = 0; i < count; ++i) { es[i].destroy(); }
        frame();
        delete[] es;
    }
    // ③ 바닥: BT 없이 같은 엔티티에서 잎 컴포넌트 떼기 + 다른 잎 붙이기만(Manager 의 붙이기·떼기 비용)
    double ft = 0.0;
    {
        Entity* es = new Entity[count];
        for (uint32_t i = 0; i < count; ++i) { yr::BehaviorLeaf<Work<0>>::enter(es[i]); }
        frame();
        const auto t0 = std::chrono::steady_clock::now();
        for (int f = 0; f < FRAMES; ++f) {
            for (uint32_t i = 0; i < count; ++i) {
                if (f & 1) { yr::BehaviorLeaf<Work<1>>::exit(es[i], BehaviorStatus::SUCCESS); yr::BehaviorLeaf<Work<0>>::enter(es[i]); }
                else { yr::BehaviorLeaf<Work<0>>::exit(es[i], BehaviorStatus::SUCCESS); yr::BehaviorLeaf<Work<1>>::enter(es[i]); }
            }
            frame();
        }
        ft = msSince(t0) / FRAMES;
        for (uint32_t i = 0; i < count; ++i) { es[i].destroy(); }
        frame();
        delete[] es;
    }
    std::printf("swap floor N=%6u  %8.3f ms/frame (%6.2f ns/entity) — Manager 떼기+붙이기(+tick)만\n", count, ft, ft * 1e6 / count);
    std::printf("transition N=%6u  BT %8.3f ms/frame (%6.2f ns/entity)   virtual %8.3f ms/frame (%6.2f ns/entity)   BT/virtual %.2f\n",
                count, bt, bt * 1e6 / count, vt, vt * 1e6 / count, bt / vt);
}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "bench") == 0) {
        bench(10000);
        bench(100000);
        Updator::finalize();
        return 0;
    }
    testSequence();
    testSequenceFailSelector();
    testConditionsAndEmpty();
    testWatchAbort();
    testStopRestartRemove();
    testStepBlackboardWait();
    testBuilderRejects();
    testDeterminism();
    yr::ManagerManager::finalize();
    Updator::finalize();
    std::printf("%s: %ld checks, %ld failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
