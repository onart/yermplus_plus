#ifndef YR_BEHAVIOR_H_
#define YR_BEHAVIOR_H_

// 행동 트리(spec-40 W1·W2a·W2b). 잎(상태)이 컴포넌트 타입이고, 트리는 잎 사이의 전이 규칙입니다.
//
//   BehaviorTreeBuilder b;
//   BlackboardSlot<bool> seen = b.slot<bool>("seen");      // 칸: bool·int32_t·float·Entity
//   b.selector();
//     b.sequence();
//       b.condition(&isSeen, "seen?", seen);              // bool(*)(const Entity&, const Blackboard&) + 감시 칸(0 개 이상)
//       b.leaf<Chase>("chase");
//     b.end();
//     b.leaf<Patrol>("patrol");
//   b.end();
//   BehaviorTree tree;
//   if (!b.build(&tree)) { ... }                          // 짝이 안 맞음·빈 트리·뿌리 둘·깊이 초과·빈 조건 함수·없는 감시 칸·자식 없는 장식자·잘못된 weight·병렬 문턱·병렬 가지끼리 같은 잎 타입. 빌더는 빈 것이 됨
//   e.addComponent<BehaviorAgent>()->start(e, &tree);     // 첫 잎까지 바로 걷고 그 잎의 onEnter 를 부름
//   e.getComponent<BehaviorAgent>()->blackboard().set(seen, true);
//
// 장식자(W2a): 바로 뒤 노드 하나를 감쌉니다(end 없음 — 그 노드가 끝나면 저절로 닫힘). 장식자를 겹쳐도 됨.
//   b.invert();  b.succeed();  b.fail();                  // 결과 뒤집기(ABORTED 는 그대로)·SUCCESS 고정·FAILURE 고정
//   b.repeat(3); b.retry(3);                              // 자식을 최대 N 번(0 = 끝없이). repeat 는 SUCCESS 면 다시·FAILURE 면 바로 FAILURE,
//                                                         //   retry 는 FAILURE 면 다시·SUCCESS 면 바로 SUCCESS. N 번 다 하면 마지막 결과
//   b.timeout(ns); b.cooldown(ns);                        // 제한 시간: 들어간 뒤 ns 안에 자식이 안 끝나면 지금 잎을 ABORTED 로 떼고 FAILURE.
//                                                         // 재사용 대기: 자식이 끝난(중단 포함) 뒤 ns 동안 들어오면 바로 FAILURE
//   b.randomSequence(); b.randomSelector(); ... b.end();  // 들어올 때마다 자식 순서를 에이전트의 Rng 로 섞어 그 순서로 순차·선택
//     b.weight(5); b.leaf<A>();                           //   weight: 바로 뒤 자식의 가중치(기본 1). 가중치 비례로 앞자리부터 뽑음(비복원)
//   e.getComponent<BehaviorAgent>()->start(e, &tree, rootRng.split(id));   // 무작위 노드용 Rng(없으면 Rng() — 모두 같은 열)
// 병렬(W2b): b.parallel(successNeeded, failureNeeded); ... b.end();     // 기본 (0, 1). 0 = 자식 모두
//   들어가면 모든 가지를 차례로 시작(가지마다 잎에 들어가거나 끝날 때까지 걸음 — 잎이 동시에 여럿). 가지가 끝날 때마다 성공·실패를 세어
//   성공 수가 문턱에 이르면 SUCCESS, 아니면 실패 수가 문턱에 이르거나 성공이 더는 불가능하면 FAILURE(ABORTED 로 끝난 가지는 실패로 셈).
//   끝나는 순간 아직 도는 가지의 잎은 ABORTED 로 떼고, 아직 시작 안 한 가지는 시작하지 않음.
//   병렬의 서로 다른 가지에 같은 잎 타입(같은 BehaviorLeaf<T, periodMS, priority>)이 있으면 build 실패 — 잎은 타입마다 컴포넌트 하나.
//   질의: activeLeafCount()·activeLeaf(i)(노드 번호 순), activeLeaf() 는 번호가 가장 작은 것. lastTransition 은 에이전트 전체의 마지막 하나.
// 시계: BT 패스가 받은 dt(ns)를 더한 정수 시계(프레임 해상도). 같은 dt 열·같은 Rng·같은 블랙보드 쓰기면 같은 전이 열.
// 반복의 자식이 잎 없이(조건만으로) 그 자리에서 끝나면 다음 회는 다음 BT 패스로 미룹니다(한 패스에서 끝없이 돌지 않게). 그동안 그 가지에 잎은 없음.
// 감시 중단은 보통 순차·선택만 봅니다(무작위 순차·선택·장식자 아래의 조건은 감시 중단에 걸리지 않음).
//
// 잎: struct Chase { BehaviorStatus tick(uint64_t dtNs, const Entity&); void onEnter(const Entity&); void onExit(const Entity&, BehaviorStatus); }
//     tick 은 필수, onEnter·onExit 는 있으면 부름. 기본 생성될 수 있어야 함(Manager 의 칸). 자료(타이머·대상)를 멤버로 가져도 됨.
//     엔진은 BehaviorLeaf<Chase, periodMS, priority> 컴포넌트로 감싸 Manager 에 둡니다. 그 상태에 있는 엔티티만 그 Manager 에 있어
//     잎 타입마다 가상 호출 한 번 + 정적 루프로 돕니다.
//
// 걷기(사건 구동): 트리는 잎이 끝날 때(tick 이 RUNNING 이 아닌 값)와 감시 칸이 바뀔 때만 걷습니다. 그 엔티티가 BT 패스 목록에 오르고,
//   BT 패스(Updatee, PRIORITY_BEHAVIOR — 응용단 기본 뒤·수거 앞)가 목록을 들어온 순서대로 처리합니다. 순차·선택·조건은 걷는 자리에서 바로
//   평가하고, 다음 잎을 붙이며 onEnter 를 그 자리에서 부릅니다. 붙인 잎의 tick 은 다음 프레임부터입니다(그 Manager 는 이번 프레임에 이미 돌았거나,
//   새로 생긴 프레임 Updatee 는 다음 프레임부터). 잎 priority 는 PRIORITY_BEHAVIOR 보다 작아야 같은 프레임에 끝이 처리됩니다.
//   트리 전체가 SUCCESS·FAILURE 로 끝나면 멈춥니다(result()). 다시 돌리려면 start.
//
// 감시 중단: 조건에 감시 칸을 주면, 그 칸에 다른 값을 쓸 때 그 엔티티가 BT 패스에 올라 지금 잎의 경로를 다시 봅니다(뿌리 쪽부터 처음 걸린 것).
//   - 지키는 조건: 지금 잎의 조상인 순차의 직계 자식 조건 중 잎의 가지보다 앞의 것이 거짓이 되면 잎을 ABORTED 로 떼고 그 조건에서 FAILURE 로 올라감.
//   - 우선 가지: 지금 잎의 조상인 선택의 직계 자식 중 잎의 가지보다 앞의 것이 감시 조건이거나 첫 자식이 감시 조건인 순차이고, 그 조건이 참이 되면
//     잎을 ABORTED 로 떼고 그 가지부터 다시 걸음.
//   감시 칸 중 무엇이 바뀌었는지는 가리지 않고 경로의 감시 조건을 모두 다시 봅니다. 조건 함수는 부작용이 없어야 합니다(컴포넌트를 붙이거나 떼지 말 것).
//
// 질의(폴링, 힙 없음): BehaviorAgent::activeLeaf·result·lastTransition·transitionCount, BehaviorTree::parent·kind·name 으로 경로.
// 이탈: 전이·중단·stop·start 다시는 onExit(결과 또는 ABORTED) 를 바로 부르고 잎을 뗍니다. 엔티티가 죽으면 수거 때 onExit(ABORTED) —
//   Manager 규칙대로 죽은 프레임의 수거 전 tick 은 한 번 더 불립니다(필요하면 tick 이 받은 엔티티를 볼 것).
//   BehaviorAgent 를 떼면(엔티티는 산 채) 지금 잎도 ABORTED 로 뗍니다.
// 스레드: 모두 tick 스레드 전용. BehaviorAgent 는 기본 인자(addComponent<BehaviorAgent>())로만 붙일 것 — 엔진이 그 저장소로 찾습니다.
// 이름(노드·칸)은 문자열 상수를 가리키기만 합니다(복사하지 않음) — 트리보다 오래 살아야 합니다.

#include <cstdint>
#include <cstring>

#include "yr_array.h"
#include "yr_generic_update.h"
#include "../math/yr_random.h"

namespace yr {

    enum class BehaviorStatus : uint8_t { RUNNING, SUCCESS, FAILURE, ABORTED };

    /// 블랙보드 칸 번호. 트리를 지은 빌더가 정합니다(다른 트리의 블랙보드에 쓰지 말 것 — 감지하지 않음).
    template<class T> struct BlackboardSlot { uint32_t index = UINT32_MAX; };

    class BehaviorTree;
    class BehaviorAgent;
    class Blackboard;

    namespace detail {
        /// 잎 타입 하나의 붙이기·떼기. BehaviorLeaf 가 타입마다 하나 만듭니다.
        struct BehaviorLeafOps {
            void (*enter)(const Entity& e);
            void (*exit)(const Entity& e, BehaviorStatus status);
        };
        using BehaviorCondition = bool (*)(const Entity& e, const Blackboard& board);

        /// 감시 열쇠: 낱값 칸은 번호, Entity 칸은 번호 | ENTITY_KEY.
        constexpr uint32_t BEHAVIOR_ENTITY_KEY = 0x80000000u;
        template<class T> struct BlackboardKind;
        template<> struct BlackboardKind<bool> { static constexpr bool ENTITY = false; };
        template<> struct BlackboardKind<int32_t> { static constexpr bool ENTITY = false; };
        template<> struct BlackboardKind<float> { static constexpr bool ENTITY = false; };
        template<> struct BlackboardKind<Entity> { static constexpr bool ENTITY = true; };

        namespace behavior_tmp {
            YR_DECLARE_MEM_SIG_CHECKER(onEnter);
            YR_DECLARE_MEM_SIG_CHECKER(onExit);
        }

        /// 잎이 끝남(BehaviorLeaf::update 가 부름). ops 로 어느 잎인지 가림(같은 타입은 동시에 하나뿐).
        void behaviorLeafDone(const Entity& e, const BehaviorLeafOps* ops, BehaviorStatus status);
        /// 끝난 잎 하나(BT 패스가 처리 전)·만료된 제한 시간 하나.
        struct BehaviorDone { const BehaviorLeafOps* ops; BehaviorStatus status; };
        struct BehaviorExpired { uint64_t gen; uint32_t node; };
    }

    /// 트리 정의. 여러 엔티티가 나눠 쓰는 읽기 전용 평평한 배열(전위 순서, 노드 0 이 뿌리).
    class BehaviorTree {
        friend class BehaviorTreeBuilder;
        friend class BehaviorAgent;
        friend class Blackboard;
        friend struct BehaviorPassAccess;
    public:
        enum class Kind : uint8_t {
            SEQUENCE, SELECTOR, CONDITION, LEAF,
            RANDOM_SEQUENCE, RANDOM_SELECTOR,                               // W2a: 섞인 순서의 순차·선택
            PARALLEL,                                                       // W2b: 모든 가지를 함께
            INVERT, SUCCEED, FAIL, REPEAT, RETRY, TIMEOUT, COOLDOWN,        // W2a: 장식자(자식 하나)
        };
        static constexpr uint32_t NONE = UINT32_MAX;
        /// 노드를 몇 겹까지(뿌리 1). 감시 중단이 경로를 고정 칸에 담습니다.
        static constexpr uint32_t MAX_DEPTH = 64;

        uint32_t nodeCount() const noexcept { return uint32_t(nodes.size()); }
        Kind kind(uint32_t node) const noexcept { return nodes[node].kind; }
        /// 뿌리면 NONE.
        uint32_t parent(uint32_t node) const noexcept { return nodes[node].parent; }
        /// 빌더에 준 이름(없으면 nullptr).
        const char* name(uint32_t node) const noexcept { return nodes[node].name; }
        uint32_t wordSlotCount() const noexcept { return uint32_t(wordNames.size()); }
        uint32_t entitySlotCount() const noexcept { return uint32_t(entityNames.size()); }
        /// 무작위 순차·선택 자식의 가중치(기본 1).
        uint32_t weight(uint32_t node) const noexcept { return nodes[node].weight; }

    private:
        struct Node {
            Kind kind;
            uint32_t parent;
            uint32_t end;                       // 서브트리 끝(전위 순서로 다음 형제의 번호)
            uint32_t watchFirst, watchCount;    // 조건의 감시 열쇠 [watchFirst, +watchCount) — watchKeys
            const detail::BehaviorLeafOps* leaf;
            detail::BehaviorCondition condition;
            const char* name;
            uint64_t param;                     // 반복·재시도 횟수, 제한 시간·재사용 대기 ns, 병렬은 성공 문턱 | 실패 문턱 << 21 | 자식 수 << 42
            uint32_t weight;                    // 무작위 부모 아래에서의 가중치
            uint32_t state;                     // 에이전트 노드 상태 칸의 첫 번호(없으면 NONE)
        };
        Array<Node> nodes;
        uint32_t stateCount = 0;                // 에이전트마다의 노드 상태 칸 수(uint64_t)
        Array<uint32_t> watchKeys;
        Array<const char*> wordNames, entityNames;
        Array<uint8_t> wordWatched, entityWatched;   // 칸마다 감시하는 조건이 있는가
    };

    /// 엔티티 하나의 블랙보드. BehaviorAgent 안에 있습니다. 낱값은 32 비트 칸, Entity 는 따로.
    class Blackboard {
        friend class BehaviorAgent;
        friend struct BehaviorPassAccess;
    public:
        template<class T> T get(BlackboardSlot<T> slot) const {
            if constexpr (detail::BlackboardKind<T>::ENTITY) {
                return entities[slot.index];
            } else {
                T v;
                std::memcpy(&v, &words[slot.index], sizeof(T));
                return v;
            }
        }
        /// 값이 바뀌고 그 칸을 감시하는 조건이 있으면 엔티티를 BT 패스에 올립니다.
        template<class T> void set(BlackboardSlot<T> slot, const T& value) {
            if constexpr (detail::BlackboardKind<T>::ENTITY) {
                if (entities[slot.index] == value) { return; }
                entities[slot.index] = value;
                if (tree->entityWatched[slot.index]) { markWatch(); }
            } else {
                uint32_t w = 0;
                std::memcpy(&w, &value, sizeof(T));
                if (words[slot.index] == w) { return; }
                words[slot.index] = w;
                if (tree->wordWatched[slot.index]) { markWatch(); }
            }
        }

    private:
        void markWatch();

        const BehaviorTree* tree = nullptr;
        Entity self = nullptr;
        Array<uint32_t> words;
        Array<Entity> entities;
        bool queued = false;      // BT 패스 목록에 있음
        bool watchDirty = false;  // 감시 칸이 바뀜
    };

    /// 지난 전이 하나. from·to 는 잎 노드 번호(없으면 NONE — 시작이면 from, 트리 끝이면 to).
    struct BehaviorTransition {
        uint32_t from = BehaviorTree::NONE;
        uint32_t to = BehaviorTree::NONE;
        BehaviorStatus status = BehaviorStatus::RUNNING;   // from 이 끝난 결과(중단이면 ABORTED)
    };

    /// 엔티티마다 붙는 행동 트리 인스턴스(지금 잎·블랙보드·질의).
    class BehaviorAgent {
        friend struct BehaviorPassAccess;
    public:
        BehaviorAgent();
        ~BehaviorAgent();
        BehaviorAgent(BehaviorAgent&& o) noexcept;
        BehaviorAgent& operator=(BehaviorAgent&& o) noexcept;

        /// 블랙보드를 0·빈 핸들로 새로 잡고 뿌리부터 걷습니다(첫 잎의 onEnter 까지 바로). 돌던 잎은 ABORTED 로 뗍니다.
        /// rng: 무작위 순차·선택이 씀(보통 상위 Rng 의 split). 무작위 노드가 없으면 안 줘도 됨.
        void start(const Entity& self, const BehaviorTree* tree, const Rng& rng = Rng());
        /// 돌던 잎(들)을 ABORTED 로 떼고 멈춥니다. result() 는 ABORTED.
        void stop();

        Blackboard& blackboard() noexcept { return board; }
        const Blackboard& blackboard() const noexcept { return board; }
        const BehaviorTree* tree() const noexcept { return board.tree; }
        /// 지금 잎 노드(여럿이면 번호가 가장 작은 것, 없으면 NONE).
        uint32_t activeLeaf() const noexcept { return leaves.empty() ? BehaviorTree::NONE : leaves[0]; }
        /// 지금 잎 수(병렬이면 여럿)와 i 번째(노드 번호 순).
        uint32_t activeLeafCount() const noexcept { return uint32_t(leaves.size()); }
        uint32_t activeLeaf(uint32_t i) const noexcept { return leaves[i]; }
        /// 도는 중이면 RUNNING, 트리가 끝났으면 그 결과, stop 이면 ABORTED.
        BehaviorStatus result() const noexcept { return outcome; }
        const BehaviorTransition& lastTransition() const noexcept { return last; }
        /// 전이 수(시작 포함). 폴링하는 쪽이 지난번과 견줘 새 전이를 압니다.
        uint32_t transitionCount() const noexcept { return transitions; }

        /// Manager 훅: 엔티티가 산 채 떼이면 지금 잎(들)을 ABORTED 로 뗍니다.
        void onDestroy(const Entity& e);

    private:
        Blackboard board;
        Array<uint32_t> leaves;                          // 지금 잎 노드(번호 순)
        Array<uint32_t> parks;                           // 다음 패스로 미룬 반복 노드
        Array<detail::BehaviorDone> dones;               // 끝난 잎(들어온 순서, BT 패스가 처리 전)
        Array<detail::BehaviorExpired> expiredList;      // 만료된 제한 시간(BT 패스가 처리 전)
        BehaviorStatus outcome = BehaviorStatus::RUNNING;
        BehaviorTransition last;
        uint32_t transitions = 0;
        Array<uint64_t> nodeState;                       // 노드 상태 칸(BehaviorTree::Node::state) — start 때 0
        Rng rng;
        uint32_t epoch = 0;                              // start·stop 마다 하나씩 — 훅 뒤에 다시 시작·멈췄는지 가림
        bool parkQueued = false;                         // BT 패스의 다음 패스 목록에 있음
    };

    /// 잎 래퍼 컴포넌트. 사용자 타입 T 의 tick 을 정적으로 부르고, 끝나면 BT 패스에 올립니다.
    template<class T, uint32_t periodMS = 0, int priority = 0>
    class BehaviorLeaf {
    public:
        T state;

        void update(size_t dtNs, const Entity& e) {
            if (finished) { return; }
            const BehaviorStatus s = state.tick(uint64_t(dtNs), e);
            if (s != BehaviorStatus::RUNNING) {
                finished = true;
                detail::behaviorLeafDone(e, &OPS, s);
            }
        }
        void onDestroy(const Entity& e) {
            if (exited) { return; }
            exited = true;
            if constexpr (HAS_EXIT) { state.onExit(e, BehaviorStatus::ABORTED); }
        }

        static void enter(const Entity& e) {
            auto p = e.addComponent<BehaviorLeaf, periodMS, priority>();
            if (!p) { return; }
            if constexpr (HAS_ENTER) { p->state.onEnter(e); }
        }
        static void exit(const Entity& e, BehaviorStatus status) {
            auto p = e.getComponent<BehaviorLeaf, periodMS, priority>();
            if (!p) { return; }
            if (!p->exited) {
                p->exited = true;
                if constexpr (HAS_EXIT) { p->state.onExit(e, status); }
            }
            e.removeComponent<BehaviorLeaf, periodMS, priority>();
        }
        static constexpr detail::BehaviorLeafOps OPS = { &BehaviorLeaf::enter, &BehaviorLeaf::exit };

    private:
        static constexpr bool HAS_ENTER = detail::behavior_tmp::has_onEnter_v<T, void(const Entity&)>;
        static constexpr bool HAS_EXIT = detail::behavior_tmp::has_onExit_v<T, void(const Entity&, BehaviorStatus)>;

        bool finished = false;
        bool exited = false;
    };

    /// 트리를 전위 순서로 쌓습니다. 잘못 쓰면 build 가 false.
    class BehaviorTreeBuilder {
    public:
        template<class T> BlackboardSlot<T> slot(const char* name) {
            BlackboardSlot<T> s;
            if constexpr (detail::BlackboardKind<T>::ENTITY) {
                s.index = uint32_t(out.entityNames.size());
                out.entityNames.pushBack(name);
                out.entityWatched.pushBack(0);
            } else {
                static_assert(sizeof(T) <= sizeof(uint32_t), "blackboard word slot");
                s.index = uint32_t(out.wordNames.size());
                out.wordNames.pushBack(name);
                out.wordWatched.pushBack(0);
            }
            return s;
        }
        void sequence(const char* name = nullptr) { open(BehaviorTree::Kind::SEQUENCE, name); }
        void selector(const char* name = nullptr) { open(BehaviorTree::Kind::SELECTOR, name); }
        void randomSequence(const char* name = nullptr) { open(BehaviorTree::Kind::RANDOM_SEQUENCE, name); }
        void randomSelector(const char* name = nullptr) { open(BehaviorTree::Kind::RANDOM_SELECTOR, name); }
        /// 병렬. successNeeded·failureNeeded: 그만큼의 가지가 성공·실패하면 끝(0 = 자식 모두). 자식 수보다 크면 build 실패.
        void parallel(uint32_t successNeeded = 0, uint32_t failureNeeded = 1, const char* name = nullptr) {
            open(BehaviorTree::Kind::PARALLEL, name, uint64_t(successNeeded) | (uint64_t(failureNeeded) << 32));
        }
        /// 장식자: 바로 뒤 노드 하나를 감쌈(end 없음).
        void invert(const char* name = nullptr) { open(BehaviorTree::Kind::INVERT, name); }
        void succeed(const char* name = nullptr) { open(BehaviorTree::Kind::SUCCEED, name); }
        void fail(const char* name = nullptr) { open(BehaviorTree::Kind::FAIL, name); }
        /// count: 최대 횟수(0 = 끝없이).
        void repeat(uint32_t count, const char* name = nullptr) { open(BehaviorTree::Kind::REPEAT, name, count); }
        void retry(uint32_t count, const char* name = nullptr) { open(BehaviorTree::Kind::RETRY, name, count); }
        void timeout(uint64_t ns, const char* name = nullptr) { open(BehaviorTree::Kind::TIMEOUT, name, ns); }
        void cooldown(uint64_t ns, const char* name = nullptr) { open(BehaviorTree::Kind::COOLDOWN, name, ns); }
        /// 바로 뒤 자식의 가중치(1 이상). 그 자식의 부모가 무작위 순차·선택이어야 함.
        void weight(uint32_t w);
        /// 연 순차·선택(무작위 포함)·병렬을 닫습니다.
        void end();
        /// 조건. 감시 칸(BlackboardSlot 들)을 주면 감시 중단에 걸립니다.
        template<class... S> void condition(detail::BehaviorCondition fn, const char* name, S... watched) {
            const uint32_t keys[sizeof...(S) + 1] = { keyOf(watched)..., 0 };
            addCondition(fn, name, keys, uint32_t(sizeof...(S)));
        }
        template<class T, uint32_t periodMS = 0, int priority = 0> void leaf(const char* name = nullptr) {
            addLeaf(&BehaviorLeaf<T, periodMS, priority>::OPS, name);
        }
        /// 다 쌓였으면 tree 로 옮기고 true. 어느 쪽이든 빌더는 빈 것이 됩니다.
        bool build(BehaviorTree* tree);

    private:
        template<class T> static uint32_t keyOf(BlackboardSlot<T> s) {
            return detail::BlackboardKind<T>::ENTITY ? (s.index | detail::BEHAVIOR_ENTITY_KEY) : s.index;
        }
        void open(BehaviorTree::Kind kind, const char* name, uint64_t param = 0);
        void addCondition(detail::BehaviorCondition fn, const char* name, const uint32_t* keys, uint32_t count);
        void addLeaf(const detail::BehaviorLeafOps* ops, const char* name);

        BehaviorTree out;
        Array<uint32_t> openStack;   // 열린 순차·선택·장식자(장식자는 자식이 끝나면 저절로 닫힘)
        uint32_t pendingWeight = 0;  // weight() 로 받아 다음 노드에 줄 가중치(0 = 없음)
        bool failed = false;
    };
}

#endif // YR_BEHAVIOR_H_
