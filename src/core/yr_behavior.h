#ifndef YR_BEHAVIOR_H_
#define YR_BEHAVIOR_H_

// 행동 트리(spec-40 W1). 잎(상태)이 컴포넌트 타입이고, 트리는 잎 사이의 전이 규칙입니다.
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
//   if (!b.build(&tree)) { ... }                          // 짝이 안 맞음·빈 트리·뿌리 둘·깊이 초과·빈 조건 함수·없는 감시 칸. 빌더는 빈 것이 됨
//   e.addComponent<BehaviorAgent>()->start(e, &tree);     // 첫 잎까지 바로 걷고 그 잎의 onEnter 를 부름
//   e.getComponent<BehaviorAgent>()->blackboard().set(seen, true);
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

        /// 잎이 끝남(BehaviorLeaf::update 가 부름).
        void behaviorLeafDone(const Entity& e, BehaviorStatus status);
    }

    /// 트리 정의. 여러 엔티티가 나눠 쓰는 읽기 전용 평평한 배열(전위 순서, 노드 0 이 뿌리).
    class BehaviorTree {
        friend class BehaviorTreeBuilder;
        friend class BehaviorAgent;
        friend class Blackboard;
        friend struct BehaviorPassAccess;
    public:
        enum class Kind : uint8_t { SEQUENCE, SELECTOR, CONDITION, LEAF };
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

    private:
        struct Node {
            Kind kind;
            uint32_t parent;
            uint32_t end;                       // 서브트리 끝(전위 순서로 다음 형제의 번호)
            uint32_t watchFirst, watchCount;    // 조건의 감시 열쇠 [watchFirst, +watchCount) — watchKeys
            const detail::BehaviorLeafOps* leaf;
            detail::BehaviorCondition condition;
            const char* name;
        };
        Array<Node> nodes;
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
        void start(const Entity& self, const BehaviorTree* tree);
        /// 돌던 잎을 ABORTED 로 떼고 멈춥니다. result() 는 ABORTED.
        void stop();

        Blackboard& blackboard() noexcept { return board; }
        const Blackboard& blackboard() const noexcept { return board; }
        const BehaviorTree* tree() const noexcept { return board.tree; }
        /// 지금 잎 노드(없으면 NONE).
        uint32_t activeLeaf() const noexcept { return active; }
        /// 도는 중이면 RUNNING, 트리가 끝났으면 그 결과, stop 이면 ABORTED.
        BehaviorStatus result() const noexcept { return outcome; }
        const BehaviorTransition& lastTransition() const noexcept { return last; }
        /// 전이 수(시작 포함). 폴링하는 쪽이 지난번과 견줘 새 전이를 압니다.
        uint32_t transitionCount() const noexcept { return transitions; }

        /// Manager 훅: 엔티티가 산 채 떼이면 지금 잎을 ABORTED 로 뗍니다.
        void onDestroy(const Entity& e);

    private:
        Blackboard board;
        uint32_t active = BehaviorTree::NONE;
        BehaviorStatus outcome = BehaviorStatus::RUNNING;
        BehaviorStatus done = BehaviorStatus::RUNNING;   // 끝난 잎의 결과(BT 패스가 처리 전)
        BehaviorTransition last;
        uint32_t transitions = 0;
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
                detail::behaviorLeafDone(e, s);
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
        /// 연 순차·선택을 닫습니다.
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
        void open(BehaviorTree::Kind kind, const char* name);
        void addCondition(detail::BehaviorCondition fn, const char* name, const uint32_t* keys, uint32_t count);
        void addLeaf(const detail::BehaviorLeafOps* ops, const char* name);

        BehaviorTree out;
        Array<uint32_t> openStack;   // 열린 순차·선택
        bool failed = false;
    };
}

#endif // YR_BEHAVIOR_H_
