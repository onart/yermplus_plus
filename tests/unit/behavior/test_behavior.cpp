// 행동 트리(spec-40 W1·W2a·W2b, src/core/yr_behavior.cpp) CPU 단위 시험과 측정. GPU 없음, Updator::update 로 몲.
//   test_behavior          순차·선택·조건의 SUCCESS·FAILURE·RUNNING 전파, 빈 합성, 진입 즉시·tick 은 다음 프레임, 같은 잎 타입 다시 들어가기,
//                          감시 중단 두 꼴(지키는 조건·우선 가지)과 onExit(ABORTED), 감시 안 하는 칸·같은 값 쓰기, stop·start 다시,
//                          BehaviorAgent 떼기·엔티티 사망 중 정리, 고정 스텝 잎, 블랙보드 네 타입, 경로 질의, 빌더 거절, 같은 dt 열 같은 전이 열
//                          W2a: 뒤집기·결과 고정, 반복·재시도 횟수와 잎 없이 끝난 회를 다음 패스로 미룸, 무작위 순차·선택(같은 Rng 같은 순서·가중치 빈도),
//                          제한 시간(만료 ABORTED·FAILURE, 제때 끝나면 안 발동, 겹친 것은 바깥), 재사용 대기(막힘·풀림·중단 뒤 대기), 빌더 거절, 결정성
//                          W2b: 병렬 끝 규칙(기본·하나 성공·k 중 m·성공 불가능), 동시 진입·나머지 ABORTED, 조건 가지, 겹친 병렬, 반복 속 병렬,
//                          가지 하나만의 지키는 조건·병렬 위 우선 가지, 두 제한 시간 동시, 중단된 가지의 재사용 대기, stop·start·떼기·사망, 빌더 거절, 결정성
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
using yr::Rng;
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
using OkP = Fixed<'p', BehaviorStatus::SUCCESS, 1>;
using OkQ = Fixed<'q', BehaviorStatus::SUCCESS, 1>;
using OkR = Fixed<'r', BehaviorStatus::SUCCESS, 1>;
using OkS = Fixed<'s', BehaviorStatus::SUCCESS, 1>;
using FailF = Fixed<'f', BehaviorStatus::FAILURE, 1>;
using SlowW = Fixed<'w', BehaviorStatus::SUCCESS, 2>;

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

// ---------------------------------------------------------------- W2a 장식자·무작위·시간

static void testDecorators() {
    BehaviorTreeBuilder b;
    b.sequence();
      b.invert(); b.leaf<FailC>();      // F → S
      b.succeed(); b.leaf<FailC>();     // F → S
      b.fail(); b.leaf<OkA>();          // S → F → 순차 실패
      b.leaf<OkB>();
    b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    CHECK(t.nodeCount() == 8);
    CHECK(t.kind(1) == BehaviorTree::Kind::INVERT && t.parent(2) == 1 && t.parent(3) == 0 && t.parent(7) == 0);
    g_log.clear();
    Entity e;
    Pointer<BehaviorAgent> a = startOn(e, &t);
    frame(); frame(); frame(); frame();
    CHECK(g_log == "+ctc-cF+ctc-cF+ata-aS");
    CHECK(a->result() == BehaviorStatus::FAILURE);
    CHECK(a->transitionCount() == 4);

    // 겹친 장식자, 조건을 감싼 장식자
    b.sequence();
      b.invert(); b.invert(); b.leaf<OkA>();
      b.invert(); b.condition(&alwaysFalse, "no");
      b.leaf<OkB>();
    b.end();
    BehaviorTree t2;
    CHECK(b.build(&t2));
    CHECK(t2.parent(3) == 2 && t2.parent(2) == 1 && t2.parent(1) == 0 && t2.parent(4) == 0 && t2.parent(6) == 0);
    g_log.clear();
    a->start(e, &t2);
    frame(); frame(); frame();
    CHECK(g_log == "+ata-aS+btb-bS");
    CHECK(a->result() == BehaviorStatus::SUCCESS);

    // 뒤집기 하나: 성공 → 실패(선택이 다음 가지로)
    b.selector(); b.invert(); b.leaf<OkA>(); b.leaf<OkB>(); b.end();
    BehaviorTree t3;
    CHECK(b.build(&t3));
    g_log.clear();
    a->start(e, &t3);
    frame(); frame();
    CHECK(g_log == "+ata-aS+btb-bS");
    CHECK(a->result() == BehaviorStatus::SUCCESS && a->lastTransition().from == 3);
    e.destroy();
    frame();
}

static void testRepeatRetry() {
    BehaviorTreeBuilder b;
    BehaviorTree rep3, rep0fail, retry3, retryOk, repForever;
    b.repeat(3); b.leaf<OkA>();
    CHECK(b.build(&rep3));
    b.repeat(0); b.leaf<FailC>();
    CHECK(b.build(&rep0fail));
    b.retry(3); b.leaf<FailC>();
    CHECK(b.build(&retry3));
    b.retry(0); b.leaf<OkA>();
    CHECK(b.build(&retryOk));
    b.repeat(0); b.leaf<OkA>();
    CHECK(b.build(&repForever));
    Entity e;
    g_log.clear();
    Pointer<BehaviorAgent> a = startOn(e, &rep3);
    frame(); frame();
    CHECK(a->result() == BehaviorStatus::RUNNING);
    frame();
    CHECK(g_log == "+ata-aS+ata-aS+ata-aS");     // 잎이 끝나면 같은 패스에서 바로 다음 회
    CHECK(a->result() == BehaviorStatus::SUCCESS && a->transitionCount() == 4);
    frame();
    CHECK(g_log == "+ata-aS+ata-aS+ata-aS");
    g_log.clear();
    a->start(e, &rep0fail);
    frame();
    CHECK(g_log == "+ctc-cF" && a->result() == BehaviorStatus::FAILURE);
    g_log.clear();
    a->start(e, &retry3);
    frame(); frame(); frame();
    CHECK(g_log == "+ctc-cF+ctc-cF+ctc-cF" && a->result() == BehaviorStatus::FAILURE);
    g_log.clear();
    a->start(e, &retryOk);
    frame();
    CHECK(g_log == "+ata-aS" && a->result() == BehaviorStatus::SUCCESS);
    g_log.clear();
    const uint32_t before = a->transitionCount();  // 전이 수는 start 를 넘어 쌓임
    a->start(e, &repForever);
    for (int i = 0; i < 10; ++i) { frame(); }
    CHECK(a->result() == BehaviorStatus::RUNNING && a->transitionCount() - before == 11);
    a->stop();
    CHECK(g_log.size() == 11 * 2 + 10 * 5 + 3);   // +a 열한 번, ta-aS 열 번, 마지막 -aA

    // 잎 없이 그 자리에서 끝나는 회는 패스마다 한 번
    b.sequence();
      b.repeat(3); b.condition(&alwaysTrue, "yes");
      b.leaf<OkB>();
    b.end();
    BehaviorTree sync;
    CHECK(b.build(&sync));
    g_log.clear();
    const uint32_t beforeSync = a->transitionCount();
    a->start(e, &sync);                           // 첫 회는 start 에서, 둘째 회는 미룸
    CHECK(a->activeLeaf() == NONE && a->result() == BehaviorStatus::RUNNING && a->transitionCount() == beforeSync);
    frame();                                      // 둘째 회, 셋째 회는 미룸
    CHECK(a->activeLeaf() == NONE && g_log.empty());
    frame();                                      // 셋째 회 → 끝 → 잎 b
    CHECK(g_log == "+b" && a->activeLeaf() == 3);
    frame();
    CHECK(a->result() == BehaviorStatus::SUCCESS);

    b.retry(2); b.condition(&alwaysFalse, "no");
    BehaviorTree syncRetry;
    CHECK(b.build(&syncRetry));
    a->start(e, &syncRetry);
    CHECK(a->result() == BehaviorStatus::RUNNING);
    frame();
    CHECK(a->result() == BehaviorStatus::FAILURE);

    b.repeat(0); b.condition(&alwaysTrue, "yes");
    BehaviorTree spin;
    CHECK(b.build(&spin));
    a->start(e, &spin);
    for (int i = 0; i < 5; ++i) { frame(); }     // 끝없이 돌지만 패스마다 한 번
    CHECK(a->result() == BehaviorStatus::RUNNING && a->activeLeaf() == NONE);
    a->stop();                                    // 미뤄 둔 회는 버림
    CHECK(a->result() == BehaviorStatus::ABORTED);
    frame();
    CHECK(a->result() == BehaviorStatus::ABORTED);
    a->start(e, &spin);
    frame();
    e.destroy();                                  // 미뤄 둔 채 사망
    frame(); frame();
}

static std::string orderOf(const BehaviorTree* t, uint64_t seed) {
    g_log.clear();
    Entity e;
    Pointer<BehaviorAgent> a = e.addComponent<BehaviorAgent>();
    a->start(e, t, Rng(seed));
    for (int i = 0; i < 5; ++i) { frame(); }
    std::string o;
    for (size_t i = 0; i + 1 < g_log.size(); ++i) { if (g_log[i] == '+') { o += g_log[i + 1]; } }
    e.destroy();
    frame();
    return o;
}

static void testRandom() {
    BehaviorTreeBuilder b;
    b.randomSequence("rs");
    b.leaf<OkP>(); b.leaf<OkQ>(); b.leaf<OkR>(); b.leaf<OkS>();
    b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    CHECK(t.kind(0) == BehaviorTree::Kind::RANDOM_SEQUENCE && t.weight(1) == 1);
    int distinct = 0;
    std::string seen[8];
    for (uint64_t seed = 0; seed < 8; ++seed) {
        const std::string o = orderOf(&t, seed);
        CHECK(o.size() == 4 && o.find('p') != std::string::npos && o.find('q') != std::string::npos
              && o.find('r') != std::string::npos && o.find('s') != std::string::npos);
        CHECK(o == orderOf(&t, seed));            // 같은 Rng 같은 순서
        bool fresh = true;
        for (int k = 0; k < distinct; ++k) { if (seen[k] == o) { fresh = false; } }
        if (fresh) { seen[distinct++] = o; }
    }
    CHECK(distinct >= 3);                          // 시드가 다르면 순서도 다름

    // 무작위 선택: 첫 성공에서 멈춤 / 모두 실패면 모두 들름. 빈 것.
    b.randomSelector(); b.leaf<OkP>(); b.leaf<OkQ>(); b.leaf<OkR>(); b.end();
    BehaviorTree sel;
    CHECK(b.build(&sel));
    CHECK(orderOf(&sel, 5).size() == 1);
    b.randomSelector(); b.leaf<FailC>(); b.leaf<FailF>(); b.end();
    BehaviorTree selFail;
    CHECK(b.build(&selFail));
    const std::string of = orderOf(&selFail, 9);
    CHECK(of == "cf" || of == "fc");
    b.randomSequence(); b.end();
    BehaviorTree emptySeq;
    CHECK(b.build(&emptySeq));
    b.randomSelector(); b.end();
    BehaviorTree emptySel;
    CHECK(b.build(&emptySel));
    Entity e;
    Pointer<BehaviorAgent> a = startOn(e, &emptySeq);
    CHECK(a->result() == BehaviorStatus::SUCCESS);
    a->start(e, &emptySel);
    CHECK(a->result() == BehaviorStatus::FAILURE);
    e.destroy();
    frame();

    // 가중치 빈도: 첫 자리로 뽑히는 비율. 400 엔티티, 상위 Rng 를 split.
    b.randomSelector(); b.weight(1); b.leaf<LoopD>(); b.weight(3); b.leaf<LoopE>(); b.end();
    BehaviorTree weighted;
    CHECK(b.build(&weighted));
    CHECK(weighted.weight(1) == 1 && weighted.weight(2) == 3);
    b.randomSelector(); b.leaf<LoopD>(); b.leaf<LoopE>(); b.end();
    BehaviorTree even;
    CHECK(b.build(&even));
    const Rng root(1234);
    Entity es[400];
    int heavy = 0, second = 0;
    for (int i = 0; i < 400; ++i) {
        Pointer<BehaviorAgent> ai = es[i].addComponent<BehaviorAgent>();
        ai->start(es[i], &weighted, root.split(uint64_t(i)));
        if (ai->activeLeaf() == 2) { ++heavy; }
        ai->start(es[i], &even, root.split(uint64_t(i) + 1000));
        if (ai->activeLeaf() == 2) { ++second; }
    }
    std::printf("random weighted 3:1 -> %d / 400, even -> %d / 400\n", heavy, second);
    CHECK(heavy >= 260 && heavy <= 340);           // 기대 300, 약 ±4.6σ
    CHECK(second >= 160 && second <= 240);         // 기대 200
    for (int i = 0; i < 400; ++i) { es[i].destroy(); }
    frame();
}

static void testTimeout() {
    BehaviorTreeBuilder b;
    b.selector();
      b.timeout(50000000ull, "50ms"); b.leaf<LoopD>();
      b.leaf<OkB>();
    b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    g_log.clear();
    Entity e;
    Pointer<BehaviorAgent> a = startOn(e, &t);
    frame(); frame(); frame();                     // 48ms
    CHECK(g_log == "+dtdtdtd");
    frame();                                       // 64ms ≥ 50 → 잎 ABORTED, 제한 시간 FAILURE → 다음 가지
    CHECK(g_log == "+dtdtdtdtd-dA+b");
    CHECK(a->lastTransition().from == 2 && a->lastTransition().to == 3 && a->lastTransition().status == BehaviorStatus::ABORTED);
    frame();
    CHECK(a->result() == BehaviorStatus::SUCCESS);

    // 제때 끝나면 안 발동(늦은 마감은 버림)
    b.sequence();
      b.timeout(50000000ull); b.leaf<OkA>();
      b.leaf<LoopE>();
    b.end();
    BehaviorTree inTime;
    CHECK(b.build(&inTime));
    g_log.clear();
    a->start(e, &inTime);
    for (int i = 0; i < 6; ++i) { frame(); }
    CHECK(g_log == "+ata-aS+etetetetete");
    CHECK(a->activeLeaf() == 3);

    // 겹친 제한 시간이 같은 프레임에 만료 → 바깥 것(안쪽 선택의 다음 가지로 가지 않음)
    b.selector();
      b.timeout(40000000ull);
        b.selector();
          b.timeout(40000000ull); b.leaf<LoopD>();
          b.leaf<LoopE>();
        b.end();
      b.leaf<OkB>();
    b.end();
    BehaviorTree nested;
    CHECK(b.build(&nested));
    a->stop();                                     // 앞 트리의 잎(e)을 기록 전에 뗌
    g_log.clear();
    a->start(e, &nested);
    frame(); frame(); frame();                     // 48ms ≥ 40
    CHECK(g_log == "+dtdtdtd-dA+b");

    // 안쪽이 먼저 만료 → 안쪽 선택의 다음 가지, 바깥은 그대로 이어 감
    b.timeout(100000000ull);
      b.selector();
        b.timeout(20000000ull); b.leaf<LoopD>();
        b.leaf<OkB>();
      b.end();
    BehaviorTree inner;
    CHECK(b.build(&inner));
    a->stop();
    g_log.clear();
    a->start(e, &inner);
    frame(); frame();                              // 32ms ≥ 20
    CHECK(g_log == "+dtdtd-dA+b");
    frame();
    CHECK(a->result() == BehaviorStatus::SUCCESS);

    // 다시 들어갈 때마다 새 마감: 회마다 32ms(잎 두 tick)로 30ms 보다 길지만 끝나는 프레임이 마감 프레임과 같으면 끝이 먼저
    b.repeat(3); b.timeout(30000000ull); b.leaf<SlowW>();
    BehaviorTree again;
    CHECK(b.build(&again));
    g_log.clear();
    a->start(e, &again);
    for (int i = 0; i < 6; ++i) { frame(); }
    CHECK(g_log == "+wtwtw-wS+wtwtw-wS+wtwtw-wS");
    CHECK(a->result() == BehaviorStatus::SUCCESS);
    e.destroy();
    frame();
}

static void testCooldown() {
    BehaviorTreeBuilder b;
    b.repeat(0);
      b.selector();
        b.cooldown(40000000ull, "40ms"); b.leaf<OkA>();
        b.leaf<OkB>();
      b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    g_log.clear();
    Entity e;
    Pointer<BehaviorAgent> a = startOn(e, &t);
    frame();                                       // 16: a 끝 → 56 까지 대기 → b
    CHECK(g_log == "+ata-aS+b");
    frame(); frame();                              // 32, 48: 아직
    CHECK(g_log == "+ata-aS+btb-bS+btb-bS+b");
    frame();                                       // 64 ≥ 56 → a
    CHECK(g_log == "+ata-aS+btb-bS+btb-bS+btb-bS+a");
    a->stop();

    // 감시 중단으로 떼여도 그때부터 대기
    BehaviorTreeBuilder b2;
    BlackboardSlot<bool> seen = b2.slot<bool>("seen");
    g_seen = seen;
    b2.selector();
      b2.sequence();
        b2.condition(&isSeen, "seen", seen);
        b2.cooldown(40000000ull); b2.leaf<LoopD>();
      b2.end();
      b2.leaf<LoopE>();
    b2.end();
    BehaviorTree w;
    CHECK(b2.build(&w));
    g_log.clear();
    a->start(e, &w);
    CHECK(g_log == "+e");
    a->blackboard().set(seen, true);
    frame();                                       // 우선 가지
    CHECK(g_log == "+ete-eA+d");
    a->blackboard().set(seen, false);
    frame();                                       // 지키는 조건 → d 중단, 대기 시작(clock c2)
    CHECK(g_log == "+ete-eA+dtd-dA+e");
    a->blackboard().set(seen, true);
    frame();                                       // c2+16: 대기 중이라 가지 실패 → e 다시
    CHECK(g_log == "+ete-eA+dtd-dA+ete-eA+e");
    a->blackboard().set(seen, false);
    frame();                                       // c2+32
    a->blackboard().set(seen, true);
    frame();                                       // c2+48 ≥ c2+40 → d
    CHECK(g_log == "+ete-eA+dtd-dA+ete-eA+etete-eA+d");
    e.destroy();
    frame();
}

static void testBuilderRejectsW2a() {
    BehaviorTree t;
    BehaviorTreeBuilder b;
    b.invert();
    CHECK(!b.build(&t));                           // 자식 없는 장식자
    b.sequence(); b.invert(); b.end();
    CHECK(!b.build(&t));                           // 장식자를 end 로 닫음
    b.invert(); b.end();
    CHECK(!b.build(&t));                           // 뿌리 장식자를 end 로 닫음(자식 없는 장식자가 지어지면 안 됨)
    b.sequence(); b.weight(2); b.leaf<OkA>(); b.end();
    CHECK(!b.build(&t));                           // 무작위 부모 밖 weight
    b.randomSequence(); b.weight(0); b.leaf<OkA>(); b.end();
    CHECK(!b.build(&t));                           // weight 0
    b.randomSequence(); b.weight(2); b.end();
    CHECK(!b.build(&t));                           // 받을 자식 없는 weight
    b.randomSequence(); b.weight(2); b.weight(3); b.leaf<OkA>(); b.end();
    CHECK(!b.build(&t));                           // weight 두 번
    b.randomSelector(); b.weight(0xFFFFFFFFu); b.leaf<OkA>(); b.weight(2); b.leaf<OkB>(); b.end();
    CHECK(!b.build(&t));                           // 가중치 합이 32 비트를 넘음
    b.invert(); b.leaf<OkA>(); b.leaf<OkB>();
    CHECK(!b.build(&t));                           // 뿌리 장식자가 닫힌 뒤 뿌리 둘
    b.repeat(2); b.timeout(5); b.invert(); b.leaf<OkA>();
    CHECK(b.build(&t));                            // 장식자 겹쳐 뿌리
    CHECK(t.nodeCount() == 4 && t.parent(3) == 2 && t.parent(2) == 1 && t.parent(1) == 0);
    b.randomSelector(); b.weight(7); b.invert(); b.leaf<OkA>(); b.leaf<OkB>(); b.end();
    CHECK(b.build(&t));                            // weight 는 장식자에도
    CHECK(t.weight(1) == 7 && t.weight(3) == 1 && t.parent(3) == 0);
}

static uint64_t runDeterminismW2a(uint64_t seed) {
    BehaviorTreeBuilder b;
    g_waitSlot = b.slot<int32_t>("wait-ms");
    BlackboardSlot<bool> seen = b.slot<bool>("seen");
    g_seen = seen;
    b.repeat(0);
      b.selector();
        b.sequence();
          b.condition(&isSeen, "seen", seen);
          b.timeout(40000000ull); b.leaf<Wait>();
        b.end();
        b.randomSelector();
          b.weight(2); b.cooldown(30000000ull); b.leaf<FailC>();
          b.retry(2); b.leaf<FailF>();
          b.randomSequence(); b.leaf<OkA>(); b.leaf<OkB>(); b.leaf<Wait>(); b.end();
          b.invert(); b.leaf<OkP>();
        b.end();
      b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    static const int dts[] = { 16, 17, 33, 1, 16, 50, 16, 16, 8, 16 };
    Entity es[64];
    uint32_t seenCount[64] = {};
    const Rng root(seed);
    for (int i = 0; i < 64; ++i) {
        Pointer<BehaviorAgent> a = es[i].addComponent<BehaviorAgent>();
        a->start(es[i], &t, root.split(uint64_t(i)));
    }
    Hash h;
    for (int f = 0; f < 120; ++f) {
        for (int i = 0; i < 64; ++i) {
            Pointer<BehaviorAgent> a = es[i].getComponent<BehaviorAgent>();
            if ((f * 7 + i * 3) % 11 == 0) { a->blackboard().set(seen, ((f + i) & 1) != 0); }
            if ((f + i) % 13 == 0) { a->blackboard().set(g_waitSlot, (f * 5 + i) % 60); }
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

static void testDeterminismW2a() {
    g_log.clear();
    const uint64_t h1 = runDeterminismW2a(77);
    const std::string log1 = g_log;
    g_log.clear();
    const uint64_t h2 = runDeterminismW2a(77);
    CHECK(h1 == h2);
    CHECK(log1 == g_log);
    CHECK(log1.size() > 1000);
    g_log.clear();
    const uint64_t h3 = runDeterminismW2a(78);
    CHECK(h3 != h1);                               // 시드가 다르면 다른 열
    std::printf("determinism W2a hash 0x%016llx, log %zu\n", (unsigned long long)h1, log1.size());
}

// ---------------------------------------------------------------- W2b 병렬

using SlowG = Fixed<'g', BehaviorStatus::SUCCESS, 3>;
static bool notSeen(const Entity&, const Blackboard& b) { return !b.get(g_seen); }

/// 기록에서 tick(tX)을 빼고 진입·이탈만. 여러 잎 타입이 한 프레임에 돌 때 tick 순서(Manager 순서)에 기대지 않으려고.
static std::string ev() {
    std::string o;
    for (size_t i = 0; i < g_log.size();) {
        if (g_log[i] == 't') { i += 2; continue; }
        const size_t n = g_log[i] == '-' ? 3 : 2;
        o.append(g_log, i, n);
        i += n;
    }
    return o;
}
static int countOf(const std::string& s, const char* what) {
    int n = 0;
    for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) { ++n; }
    return n;
}

static void testParallelRules() {
    BehaviorTreeBuilder b;
    Entity e;
    Pointer<BehaviorAgent> a = e.addComponent<BehaviorAgent>();

    // 기본 (0, 1): 모두 성공해야 성공. 들어갈 때 가지마다 바로.
    b.parallel(); b.leaf<SlowW>(); b.leaf<OkA>(); b.end();
    BehaviorTree all;
    CHECK(b.build(&all));
    CHECK(all.kind(0) == BehaviorTree::Kind::PARALLEL);
    g_log.clear();
    a->start(e, &all);
    CHECK(ev() == "+w+a");
    CHECK(a->activeLeafCount() == 2 && a->activeLeaf(0) == 1 && a->activeLeaf(1) == 2 && a->activeLeaf() == 1);
    frame();
    CHECK(ev() == "+w+a-aS" && a->activeLeafCount() == 1 && a->activeLeaf() == 1 && a->result() == BehaviorStatus::RUNNING);
    frame();
    CHECK(ev() == "+w+a-aS-wS" && a->result() == BehaviorStatus::SUCCESS && a->activeLeafCount() == 0);

    // 기본: 하나라도 실패하면 실패, 나머지는 ABORTED
    b.parallel(); b.leaf<LoopD>(); b.leaf<FailC>(); b.end();
    BehaviorTree oneFail;
    CHECK(b.build(&oneFail));
    g_log.clear();
    a->start(e, &oneFail);
    frame();
    CHECK(ev() == "+d+c-cF-dA" && a->result() == BehaviorStatus::FAILURE && a->activeLeafCount() == 0);
    CHECK(a->lastTransition().to == NONE && a->lastTransition().status == BehaviorStatus::FAILURE);

    // (1, 0): 하나 성공이면 성공
    b.parallel(1, 0); b.leaf<LoopD>(); b.leaf<OkA>(); b.end();
    BehaviorTree first;
    CHECK(b.build(&first));
    g_log.clear();
    a->start(e, &first);
    frame();
    CHECK(ev() == "+d+a-aS-dA" && a->result() == BehaviorStatus::SUCCESS);
    // (1, 0) 모두 실패면 실패(둘 다 끝난 뒤)
    b.parallel(1, 0); b.leaf<FailC>(); b.leaf<FailF>(); b.end();
    BehaviorTree allFail;
    CHECK(b.build(&allFail));
    g_log.clear();
    a->start(e, &allFail);
    frame();
    CHECK(countOf(ev(), "-cF") == 1 && countOf(ev(), "-fF") == 1 && a->result() == BehaviorStatus::FAILURE);

    // (2, 0): 셋 중 둘
    b.parallel(2, 0); b.leaf<OkA>(); b.leaf<FailC>(); b.leaf<SlowW>(); b.end();
    BehaviorTree twoOfThree;
    CHECK(b.build(&twoOfThree));
    g_log.clear();
    a->start(e, &twoOfThree);
    frame();
    CHECK(a->result() == BehaviorStatus::RUNNING && a->activeLeafCount() == 1);
    frame();
    CHECK(a->result() == BehaviorStatus::SUCCESS && countOf(ev(), "-wS") == 1);

    // 성공이 더는 불가능하면 실패 문턱 전이라도 실패
    b.parallel(2, 0); b.leaf<FailC>(); b.leaf<FailF>(); b.leaf<LoopD>(); b.end();
    BehaviorTree hopeless;
    CHECK(b.build(&hopeless));
    g_log.clear();
    a->start(e, &hopeless);
    frame();
    CHECK(a->result() == BehaviorStatus::FAILURE && countOf(ev(), "-dA") == 1 && a->activeLeafCount() == 0);

    // 조건만 있는 가지: 들어갈 때 그 자리에서 셈
    b.parallel(); b.condition(&alwaysTrue, "yes"); b.leaf<OkA>(); b.end();
    BehaviorTree condBranch;
    CHECK(b.build(&condBranch));
    g_log.clear();
    a->start(e, &condBranch);
    CHECK(ev() == "+a");
    frame();
    CHECK(a->result() == BehaviorStatus::SUCCESS);
    b.parallel(); b.condition(&alwaysFalse, "no"); b.leaf<LoopD>(); b.end();
    BehaviorTree condFail;
    CHECK(b.build(&condFail));
    g_log.clear();
    a->start(e, &condFail);                        // 첫 가지가 실패 → 병렬 끝, 둘째 가지는 시작하지 않음
    CHECK(ev() == "" && a->result() == BehaviorStatus::FAILURE && a->activeLeafCount() == 0);
    // 같은 걷기가 다른 잎으로 이어져도 버린 가지는 시작하지 않음
    b.selector(); b.parallel(); b.condition(&alwaysFalse, "no"); b.leaf<LoopD>(); b.end(); b.leaf<OkB>(); b.end();
    BehaviorTree condOnward;
    CHECK(b.build(&condOnward));
    g_log.clear();
    a->start(e, &condOnward);
    CHECK(ev() == "+b" && a->activeLeafCount() == 1);
    frame();
    CHECK(a->result() == BehaviorStatus::SUCCESS && countOf(ev(), "+d") == 0);

    // 빈 병렬은 성공
    b.parallel(); b.end();
    BehaviorTree empty;
    CHECK(b.build(&empty));
    a->start(e, &empty);
    CHECK(a->result() == BehaviorStatus::SUCCESS);
    e.destroy();
    frame();
}

static void testParallelNesting() {
    BehaviorTreeBuilder b;
    Entity e;
    Pointer<BehaviorAgent> a = e.addComponent<BehaviorAgent>();

    // 겹친 병렬, 끝난 뒤 이어가기
    b.sequence();
      b.parallel();
        b.parallel(); b.leaf<OkA>(); b.leaf<OkB>(); b.end();
        b.leaf<SlowW>();
      b.end();
      b.leaf<OkP>();
    b.end();
    BehaviorTree nested;
    CHECK(b.build(&nested));
    g_log.clear();
    a->start(e, &nested);
    CHECK(ev() == "+a+b+w" && a->activeLeafCount() == 3);
    frame();
    CHECK(a->activeLeafCount() == 1 && a->activeLeaf() == 5);
    frame();
    CHECK(countOf(ev(), "+p") == 1 && a->activeLeaf() == 6);
    frame();
    CHECK(a->result() == BehaviorStatus::SUCCESS);

    // 반복 속 병렬: 잎이 있으면 같은 패스에서 다음 회
    b.repeat(2); b.parallel(); b.leaf<OkA>(); b.leaf<OkB>(); b.end();
    BehaviorTree rep;
    CHECK(b.build(&rep));
    g_log.clear();
    a->start(e, &rep);
    frame();
    CHECK(countOf(ev(), "+a") == 2 && countOf(ev(), "+b") == 2 && a->activeLeafCount() == 2);
    frame();
    CHECK(a->result() == BehaviorStatus::SUCCESS && countOf(ev(), "+a") == 2);

    // 반복 속 병렬, 가지가 모두 조건: 회마다 다음 패스로
    b.repeat(3); b.parallel(); b.condition(&alwaysTrue, "y1"); b.condition(&alwaysTrue, "y2"); b.end();
    BehaviorTree sync;
    CHECK(b.build(&sync));
    a->start(e, &sync);
    frame();
    CHECK(a->result() == BehaviorStatus::RUNNING);
    frame();
    CHECK(a->result() == BehaviorStatus::SUCCESS);

    // 반복이 두 가지에 따로: 둘 다 미뤘다가 다음 패스에 둘 다 이어 감
    b.parallel();
      b.repeat(2); b.condition(&alwaysTrue, "y1");
      b.repeat(2); b.condition(&alwaysTrue, "y2");
    b.end();
    BehaviorTree twoParks;
    CHECK(b.build(&twoParks));
    a->start(e, &twoParks);
    CHECK(a->result() == BehaviorStatus::RUNNING && a->activeLeafCount() == 0);
    frame();
    CHECK(a->result() == BehaviorStatus::SUCCESS);
    e.destroy();
    frame();
}

static void testParallelAborts() {
    BehaviorTreeBuilder b;
    BlackboardSlot<bool> seen = b.slot<bool>("seen");
    g_seen = seen;
    // 지키는 조건은 자기 가지만 중단
    b.parallel(1, 2);
      b.sequence(); b.condition(&notSeen, "!seen", seen); b.leaf<LoopD>(); b.end();
      b.leaf<LoopE>();
    b.end();
    BehaviorTree guard;
    CHECK(b.build(&guard));
    Entity e;
    Pointer<BehaviorAgent> a = e.addComponent<BehaviorAgent>();
    g_log.clear();
    a->start(e, &guard);
    CHECK(ev() == "+d+e");
    a->blackboard().set(seen, true);
    frame();
    CHECK(ev() == "+d+e-dA" && a->activeLeafCount() == 1 && a->activeLeaf() == 4 && a->result() == BehaviorStatus::RUNNING);

    // 병렬 위의 우선 가지는 병렬 전체를 중단
    BehaviorTreeBuilder b2;
    seen = b2.slot<bool>("seen");
    g_seen = seen;
    b2.selector();
      b2.sequence(); b2.condition(&isSeen, "seen", seen); b2.leaf<OkA>(); b2.end();
      b2.parallel(); b2.leaf<LoopD>(); b2.leaf<LoopE>(); b2.end();
    b2.end();
    BehaviorTree prio;
    CHECK(b2.build(&prio));
    g_log.clear();
    a->start(e, &prio);
    CHECK(ev() == "-eA+d+e");                      // 앞 트리의 e 를 떼고 시작
    a->blackboard().set(seen, true);
    frame();
    CHECK(ev() == "-eA+d+e-dA-eA+a" && a->activeLeafCount() == 1);

    // 따로 떨어진 두 가지의 제한 시간이 같은 프레임에 만료 → 둘 다
    BehaviorTreeBuilder b3;
    b3.parallel(1, 0);
      b3.timeout(40000000ull); b3.leaf<LoopD>();
      b3.timeout(40000000ull); b3.leaf<LoopE>();
    b3.end();
    BehaviorTree twoTimeouts;
    CHECK(b3.build(&twoTimeouts));
    a->stop();
    g_log.clear();
    a->start(e, &twoTimeouts);
    frame(); frame();
    CHECK(a->result() == BehaviorStatus::RUNNING && a->activeLeafCount() == 2);
    frame();                                       // 48ms ≥ 40
    CHECK(ev() == "+d+e-dA-eA" && a->result() == BehaviorStatus::FAILURE);

    // 병렬이 끝나며 중단한 가지의 재사용 대기는 그때부터
    b3.repeat(0);
      b3.selector();
        b3.parallel(1, 0);
          b3.cooldown(40000000ull); b3.leaf<LoopD>();
          b3.leaf<OkA>();
        b3.end();
        b3.leaf<OkB>();
      b3.end();
    BehaviorTree cool;
    CHECK(b3.build(&cool));
    g_log.clear();
    a->start(e, &cool);
    frame();                                       // 16: a 성공 → 병렬 성공, d 중단(56 까지 대기) → 다시: d 막힘, a
    CHECK(ev() == "+d+a-aS-dA+a");
    frame(); frame();                              // 32, 48
    CHECK(countOf(ev(), "+d") == 1);
    frame();                                       // 64 ≥ 56
    CHECK(countOf(ev(), "+d") == 2 && a->activeLeafCount() == 2);
    e.destroy();
    frame();
}

static void testParallelLifecycle() {
    BehaviorTreeBuilder b;
    b.parallel(); b.leaf<LoopD>(); b.leaf<LoopE>(); b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    Entity e;
    g_log.clear();
    Pointer<BehaviorAgent> a = startOn(e, &t);
    CHECK(ev() == "+d+e");
    a->stop();
    CHECK(ev() == "+d+e-dA-eA" && a->result() == BehaviorStatus::ABORTED && a->activeLeafCount() == 0);
    CHECK(a->lastTransition().from == 1 && a->lastTransition().status == BehaviorStatus::ABORTED);
    frame();
    g_log.clear();
    a->start(e, &t);
    a->start(e, &t);                               // 다시 시작: 모든 잎을 ABORTED 로
    CHECK(ev() == "+d+e-dA-eA+d+e");
    e.removeComponent<BehaviorAgent>();            // 산 채 떼면 모든 잎을 ABORTED 로
    CHECK(ev() == "+d+e-dA-eA+d+e-dA-eA");
    CHECK(!e.getComponent<yr::BehaviorLeaf<LoopD>>() && !e.getComponent<yr::BehaviorLeaf<LoopE>>());
    frame();
    g_log.clear();
    a = startOn(e, &t);
    e.destroy();                                   // 사망: 잎마다 수거 때 onExit(ABORTED) 한 번
    frame();
    CHECK(countOf(ev(), "-dA") == 1 && countOf(ev(), "-eA") == 1);
    frame();
    CHECK(countOf(ev(), "-dA") == 1 && countOf(ev(), "-eA") == 1);
}

static void testBuilderRejectsW2b() {
    BehaviorTree t;
    BehaviorTreeBuilder b;
    b.parallel(); b.leaf<OkA>(); b.leaf<OkA>(); b.end();
    CHECK(!b.build(&t));                           // 두 가지에 같은 잎 타입
    b.parallel(); b.sequence(); b.leaf<OkB>(); b.leaf<OkA>(); b.end(); b.invert(); b.leaf<OkA>(); b.end();
    CHECK(!b.build(&t));                           // 깊은 곳에서 겹침
    b.parallel(); b.parallel(); b.leaf<OkA>(); b.leaf<OkB>(); b.end(); b.leaf<OkA>(); b.end();
    CHECK(!b.build(&t));                           // 안쪽 병렬과 바깥 가지
    b.parallel(3, 0); b.leaf<OkA>(); b.leaf<OkB>(); b.end();
    CHECK(!b.build(&t));                           // 성공 문턱 > 자식 수
    b.parallel(0, 3); b.leaf<OkA>(); b.leaf<OkB>(); b.end();
    CHECK(!b.build(&t));                           // 실패 문턱 > 자식 수
    b.parallel(); b.sequence(); b.leaf<OkA>(); b.leaf<OkA>(); b.end(); b.leaf<OkB>(); b.end();
    CHECK(b.build(&t));                            // 같은 가지 안의 같은 타입은 됨(동시가 아님)
    b.sequence(); b.parallel(); b.leaf<OkA>(); b.leaf<OkB>(); b.end(); b.parallel(); b.leaf<OkA>(); b.leaf<OkB>(); b.end(); b.end();
    CHECK(b.build(&t));                            // 차례로 오는 두 병렬은 됨
    b.parallel(2, 2); b.leaf<OkA>(); b.leaf<OkB>(); b.end();
    CHECK(b.build(&t));
}

static uint64_t runDeterminismW2b(uint64_t seed) {
    BehaviorTreeBuilder b;
    g_waitSlot = b.slot<int32_t>("wait-ms");
    BlackboardSlot<bool> seen = b.slot<bool>("seen");
    g_seen = seen;
    b.repeat(0);
      b.selector();
        b.sequence();
          b.condition(&isSeen, "seen", seen);
          b.parallel(1, 0);
            b.timeout(40000000ull); b.leaf<Wait>();
            b.sequence(); b.leaf<OkA>(); b.leaf<SlowG>(); b.end();
          b.end();
        b.end();
        b.parallel(2, 0);
          b.randomSelector(); b.leaf<FailC>(); b.leaf<OkP>(); b.end();
          b.cooldown(30000000ull); b.leaf<SlowW>();
          b.sequence(); b.condition(&notSeen, "!seen", seen); b.leaf<LoopD>(); b.end();
        b.end();
      b.end();
    BehaviorTree t;
    CHECK(b.build(&t));
    static const int dts[] = { 16, 17, 33, 1, 16, 50, 16, 16, 8, 16 };
    Entity es[64];
    uint32_t seenCount[64] = {};
    const Rng root(seed);
    for (int i = 0; i < 64; ++i) {
        Pointer<BehaviorAgent> a = es[i].addComponent<BehaviorAgent>();
        a->start(es[i], &t, root.split(uint64_t(i)));
    }
    Hash h;
    for (int f = 0; f < 120; ++f) {
        for (int i = 0; i < 64; ++i) {
            Pointer<BehaviorAgent> a = es[i].getComponent<BehaviorAgent>();
            if ((f * 7 + i * 3) % 11 == 0) { a->blackboard().set(seen, ((f + i) & 1) != 0); }
            if ((f + i) % 13 == 0) { a->blackboard().set(g_waitSlot, (f * 5 + i) % 60); }
        }
        frame(dts[f % 10]);
        for (int i = 0; i < 64; ++i) {
            Pointer<BehaviorAgent> a = es[i].getComponent<BehaviorAgent>();
            if (a->transitionCount() != seenCount[i]) {
                seenCount[i] = a->transitionCount();
                h.add(uint64_t(i) | (uint64_t(a->lastTransition().from) << 8) | (uint64_t(a->lastTransition().to) << 24) | (uint64_t(a->lastTransition().status) << 40));
                h.add(a->activeLeafCount());
            }
        }
    }
    for (int i = 0; i < 64; ++i) { es[i].destroy(); }
    frame();
    return h.h;
}

static void testDeterminismW2b() {
    g_log.clear();
    const uint64_t h1 = runDeterminismW2b(91);
    const std::string log1 = g_log;
    g_log.clear();
    const uint64_t h2 = runDeterminismW2b(91);
    CHECK(h1 == h2);
    CHECK(log1 == g_log);
    CHECK(log1.size() > 1000);
    g_log.clear();
    CHECK(runDeterminismW2b(92) != h1);
    std::printf("determinism W2b hash 0x%016llx, log %zu\n", (unsigned long long)h1, log1.size());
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
    testDecorators();
    testRepeatRetry();
    testRandom();
    testTimeout();
    testCooldown();
    testBuilderRejectsW2a();
    testDeterminismW2a();
    testParallelRules();
    testParallelNesting();
    testParallelAborts();
    testParallelLifecycle();
    testBuilderRejectsW2b();
    testDeterminismW2b();
    yr::ManagerManager::finalize();
    Updator::finalize();
    std::printf("%s: %ld checks, %ld failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
