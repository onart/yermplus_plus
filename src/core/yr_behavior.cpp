#include "yr_behavior.h"

#include "yr_log.h"
#include "yr_update_priority.h"

namespace yr {

    namespace {
        /// BT 패스. 끝난 잎·감시 칸이 바뀐 엔티티를 들어온 순서대로 처리합니다. BehaviorAgent 가 하나라도 있는 동안 삽니다.
        class BehaviorPass final : public Updatee {
        public:
            BehaviorPass() : Updatee(Duration(), PRIORITY_BEHAVIOR) {}
            Array<Entity> queue;
        private:
            void update(Duration) override;
        };

        BehaviorPass* pass = nullptr;
        uint32_t agentCount = 0;      // 살아 있는 BehaviorAgent 객체 수(Manager 의 묘비 칸 포함)
        bool passRunning = false;
    }

    /// 걷기. BehaviorAgent 의 this 는 사용자 훅(onEnter·onExit) 뒤에 옮겨졌을 수 있어(다른 엔티티에 BehaviorAgent 를 붙이면 Manager 가 자람)
    /// 늘 Pointer(칸을 거쳐 역참조 — 옮겨져도 맞고, 떼이면 빔)로 닿습니다. 훅 뒤에는 떼였는지(!a)·다시 시작했는지만 봅니다.
    struct BehaviorPassAccess {
        using Agent = Pointer<BehaviorAgent>;

        static void enqueue(Blackboard& b) {
            if (b.queued || !pass) { return; }
            b.queued = true;
            pass->queue.pushBack(b.self);
        }

        static void leafDone(const Entity& e, BehaviorStatus status) {
            Agent a = e.getComponent<BehaviorAgent>();
            if (!a) { return; }
            a->done = status;
            enqueue(a->board);
        }

        /// n 이 NONE 이 아니면 n 으로 내려가고, NONE 이면 노드 c 가 결과 r 로 끝난 데서 올라갑니다. 잎에 들어가거나 트리가 끝나면 멈춤.
        /// 부르는 쪽이 last.from·last.status 를 먼저 적어 둡니다. 잎에 들어갈 때 onEnter 가 마지막 일입니다.
        static void walk(const Agent& a, const Entity& e, uint32_t n, uint32_t c, BehaviorStatus r) {
            const BehaviorTree& t = *a->board.tree;
            for (;;) {
                if (n != BehaviorTree::NONE) {
                    const BehaviorTree::Node& d = t.nodes[n];
                    if (d.kind == BehaviorTree::Kind::LEAF) {
                        a->active = n;
                        a->last.to = n;
                        ++a->transitions;
                        d.leaf->enter(e);
                        return;
                    }
                    if (d.kind == BehaviorTree::Kind::CONDITION) {
                        r = d.condition(e, a->board) ? BehaviorStatus::SUCCESS : BehaviorStatus::FAILURE;
                        c = n;
                        n = BehaviorTree::NONE;
                        continue;
                    }
                    if (n + 1 == d.end) {   // 빈 순차는 성공, 빈 선택은 실패
                        r = d.kind == BehaviorTree::Kind::SEQUENCE ? BehaviorStatus::SUCCESS : BehaviorStatus::FAILURE;
                        c = n;
                        n = BehaviorTree::NONE;
                        continue;
                    }
                    n = n + 1;
                    continue;
                }
                const uint32_t p = t.nodes[c].parent;
                if (p == BehaviorTree::NONE) {
                    a->active = BehaviorTree::NONE;
                    a->outcome = r;
                    a->last.to = BehaviorTree::NONE;
                    ++a->transitions;
                    return;
                }
                const BehaviorTree::Kind pk = t.nodes[p].kind;
                const bool onward = (pk == BehaviorTree::Kind::SEQUENCE && r == BehaviorStatus::SUCCESS)
                                 || (pk == BehaviorTree::Kind::SELECTOR && r == BehaviorStatus::FAILURE);
                if (onward && t.nodes[c].end != t.nodes[p].end) {
                    n = t.nodes[c].end;
                    continue;
                }
                c = p;   // 순차의 실패·끝까지 성공, 선택의 성공·끝까지 실패는 r 그대로 올라감
            }
        }

        static void process(const Entity& e) {
            Agent a = e.getComponent<BehaviorAgent>();
            if (!a || !e.isAlive()) { return; }
            a->board.queued = false;
            if (a->done != BehaviorStatus::RUNNING) {
                const BehaviorStatus s = a->done;
                a->done = BehaviorStatus::RUNNING;
                const uint32_t leaf = a->active;
                if (leaf != BehaviorTree::NONE) {
                    const BehaviorTree* t = a->board.tree;
                    a->active = BehaviorTree::NONE;
                    a->last.from = leaf;
                    a->last.status = s;
                    t->nodes[leaf].leaf->exit(e, s);
                    if (!a || a->board.tree != t || a->active != BehaviorTree::NONE) { return; }   // onExit 가 다시 시작·뗌
                    walk(a, e, BehaviorTree::NONE, leaf, s);
                    if (!a) { return; }
                }
            }
            if (!a->board.watchDirty) { return; }
            a->board.watchDirty = false;
            const uint32_t leaf = a->active;
            if (leaf == BehaviorTree::NONE) { return; }
            const BehaviorTree& t = *a->board.tree;

            // 뿌리부터 잎까지의 경로.
            uint32_t path[BehaviorTree::MAX_DEPTH];
            uint32_t depth = 0;
            for (uint32_t k = leaf; k != BehaviorTree::NONE; k = t.nodes[k].parent) { path[depth++] = k; }
            for (uint32_t i = depth - 1; i > 0; --i) {
                const uint32_t p = path[i];
                const uint32_t onPath = path[i - 1];
                const BehaviorTree::Kind pk = t.nodes[p].kind;
                for (uint32_t c = p + 1; c < onPath; c = t.nodes[c].end) {
                    const BehaviorTree::Node& cn = t.nodes[c];
                    if (pk == BehaviorTree::Kind::SEQUENCE) {
                        // 지키는 조건이 거짓이 됨 → 그 조건에서 FAILURE 로 올라감
                        if (cn.kind != BehaviorTree::Kind::CONDITION || cn.watchCount == 0) { continue; }
                        if (cn.condition(e, a->board)) { continue; }
                        a->active = BehaviorTree::NONE;
                        a->last.from = leaf;
                        a->last.status = BehaviorStatus::ABORTED;
                        t.nodes[leaf].leaf->exit(e, BehaviorStatus::ABORTED);
                        if (!a || a->board.tree != &t || a->active != BehaviorTree::NONE) { return; }
                        walk(a, e, BehaviorTree::NONE, c, BehaviorStatus::FAILURE);
                        return;
                    }
                    if (pk == BehaviorTree::Kind::SELECTOR) {
                        // 더 우선인 가지의 감시 조건이 참이 됨 → 그 가지부터 다시
                        uint32_t g = BehaviorTree::NONE;
                        if (cn.kind == BehaviorTree::Kind::CONDITION) { g = c; }
                        if (cn.kind == BehaviorTree::Kind::SEQUENCE && c + 1 < cn.end && t.nodes[c + 1].kind == BehaviorTree::Kind::CONDITION) { g = c + 1; }
                        if (g == BehaviorTree::NONE || t.nodes[g].watchCount == 0) { continue; }
                        if (!t.nodes[g].condition(e, a->board)) { continue; }
                        a->active = BehaviorTree::NONE;
                        a->last.from = leaf;
                        a->last.status = BehaviorStatus::ABORTED;
                        t.nodes[leaf].leaf->exit(e, BehaviorStatus::ABORTED);
                        if (!a || a->board.tree != &t || a->active != BehaviorTree::NONE) { return; }
                        walk(a, e, c, BehaviorTree::NONE, BehaviorStatus::RUNNING);
                        return;
                    }
                }
            }
        }
    };

    namespace {
        void BehaviorPass::update(Duration) {
            passRunning = true;
            for (size_t i = 0; i < queue.size(); ++i) {   // 처리 중 새로 오른 것도 이번에
                const Entity e = queue[i];
                BehaviorPassAccess::process(e);
            }
            queue.clear();
            passRunning = false;
            if (agentCount == 0) {
                pass = nullptr;
                delete this;
            }
        }
    }

    void detail::behaviorLeafDone(const Entity& e, BehaviorStatus status) {
        BehaviorPassAccess::leafDone(e, status);
    }

    void Blackboard::markWatch() {
        watchDirty = true;
        BehaviorPassAccess::enqueue(*this);
    }

    // ---- BehaviorAgent -----------------------------------------------------------

    BehaviorAgent::BehaviorAgent() {
        if (agentCount++ == 0 && !pass) { pass = new BehaviorPass; }
    }

    BehaviorAgent::~BehaviorAgent() {
        if (--agentCount == 0 && pass && !passRunning) {
            delete pass;
            pass = nullptr;
        }
    }

    BehaviorAgent::BehaviorAgent(BehaviorAgent&& o) noexcept
        : board(static_cast<Blackboard&&>(o.board)), active(o.active), outcome(o.outcome), done(o.done), last(o.last), transitions(o.transitions) {
        ++agentCount;
    }

    BehaviorAgent& BehaviorAgent::operator=(BehaviorAgent&& o) noexcept {
        board = static_cast<Blackboard&&>(o.board);
        active = o.active;
        outcome = o.outcome;
        done = o.done;
        last = o.last;
        transitions = o.transitions;
        return *this;
    }

    void BehaviorAgent::start(const Entity& self, const BehaviorTree* tree) {
        const Entity e = self;
        const uint32_t old = active;
        if (old != BehaviorTree::NONE) {
            const BehaviorTree* oldTree = board.tree;
            active = BehaviorTree::NONE;
            oldTree->nodes[old].leaf->exit(e, BehaviorStatus::ABORTED);   // this 가 옮겨졌을 수 있음 — 아래는 a 로
        }
        Pointer<BehaviorAgent> a = e.getComponent<BehaviorAgent>();
        if (!a) {
            YR_DEBUG_ALERT("BehaviorAgent::start: the entity has no BehaviorAgent (addComponent<BehaviorAgent>() with default arguments)");
            return;
        }
        Blackboard& b = a->board;
        b.tree = tree;
        b.self = e;
        b.words.clear();
        b.words.resize(tree->wordNames.size(), 0u);
        b.entities.clear();
        b.entities.resize(tree->entityNames.size(), Entity(nullptr));
        b.watchDirty = false;
        a->done = BehaviorStatus::RUNNING;
        a->outcome = BehaviorStatus::RUNNING;
        a->last.from = old;
        a->last.status = old != BehaviorTree::NONE ? BehaviorStatus::ABORTED : BehaviorStatus::RUNNING;
        BehaviorPassAccess::walk(a, e, 0, BehaviorTree::NONE, BehaviorStatus::RUNNING);
    }

    void BehaviorAgent::stop() {
        const uint32_t old = active;
        active = BehaviorTree::NONE;
        outcome = BehaviorStatus::ABORTED;
        done = BehaviorStatus::RUNNING;
        if (old == BehaviorTree::NONE) { return; }
        last.from = old;
        last.to = BehaviorTree::NONE;
        last.status = BehaviorStatus::ABORTED;
        ++transitions;
        const Entity e = board.self;
        board.tree->nodes[old].leaf->exit(e, BehaviorStatus::ABORTED);   // 마지막 일(this 가 옮겨질 수 있음)
    }

    void BehaviorAgent::onDestroy(const Entity& e) {
        if (active == BehaviorTree::NONE || !e.isAlive()) { return; }   // 엔티티 사망이면 잎은 자기 수거 때 onExit(ABORTED)
        const uint32_t old = active;
        active = BehaviorTree::NONE;
        board.tree->nodes[old].leaf->exit(e, BehaviorStatus::ABORTED);
    }

    // ---- BehaviorTreeBuilder -----------------------------------------------------

    void BehaviorTreeBuilder::open(BehaviorTree::Kind kind, const char* name) {
        if (failed) { return; }
        if ((!out.nodes.empty() && openStack.empty()) || openStack.size() + 1 > BehaviorTree::MAX_DEPTH) { failed = true; return; }
        const uint32_t index = uint32_t(out.nodes.size());
        out.nodes.pushBack(BehaviorTree::Node{ kind, openStack.empty() ? BehaviorTree::NONE : openStack.back(), 0, 0, 0, nullptr, nullptr, name });
        openStack.pushBack(index);
    }

    void BehaviorTreeBuilder::end() {
        if (failed) { return; }
        if (openStack.empty()) { failed = true; return; }
        out.nodes[openStack.back()].end = uint32_t(out.nodes.size());
        openStack.popBack();
    }

    void BehaviorTreeBuilder::addCondition(detail::BehaviorCondition fn, const char* name, const uint32_t* keys, uint32_t count) {
        if (failed) { return; }
        if (!fn || (!out.nodes.empty() && openStack.empty()) || openStack.size() + 1 > BehaviorTree::MAX_DEPTH) { failed = true; return; }
        const uint32_t index = uint32_t(out.nodes.size());
        const uint32_t first = uint32_t(out.watchKeys.size());
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t k = keys[i];
            if (k & detail::BEHAVIOR_ENTITY_KEY) {
                const uint32_t s = k & ~detail::BEHAVIOR_ENTITY_KEY;
                if (s >= out.entityWatched.size()) { failed = true; return; }
                out.entityWatched[s] = 1;
            } else {
                if (k >= out.wordWatched.size()) { failed = true; return; }
                out.wordWatched[k] = 1;
            }
            out.watchKeys.pushBack(k);
        }
        out.nodes.pushBack(BehaviorTree::Node{ BehaviorTree::Kind::CONDITION, openStack.empty() ? BehaviorTree::NONE : openStack.back(),
                                                index + 1, first, count, nullptr, fn, name });
    }

    void BehaviorTreeBuilder::addLeaf(const detail::BehaviorLeafOps* ops, const char* name) {
        if (failed) { return; }
        if ((!out.nodes.empty() && openStack.empty()) || openStack.size() + 1 > BehaviorTree::MAX_DEPTH) { failed = true; return; }
        const uint32_t index = uint32_t(out.nodes.size());
        out.nodes.pushBack(BehaviorTree::Node{ BehaviorTree::Kind::LEAF, openStack.empty() ? BehaviorTree::NONE : openStack.back(),
                                                index + 1, 0, 0, ops, nullptr, name });
    }

    bool BehaviorTreeBuilder::build(BehaviorTree* tree) {
        const bool ok = !failed && !out.nodes.empty() && openStack.empty();
        if (ok) { *tree = static_cast<BehaviorTree&&>(out); }
        out = BehaviorTree();
        openStack.clear();
        failed = false;
        return ok;
    }
}
