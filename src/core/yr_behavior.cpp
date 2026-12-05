#include "yr_behavior.h"

#include "yr_log.h"
#include "yr_update_priority.h"

namespace yr {

    namespace {
        /// 제한 시간 마감 하나. gen 은 들어갈 때마다 새로 받는 전역 번호 — 에이전트의 노드 상태 칸과 같을 때만 유효.
        struct BehaviorDeadline {
            uint64_t at;
            uint64_t gen;
            Entity e;
            uint32_t node;
        };

        /// BT 패스. 끝난 잎·감시 칸이 바뀐 엔티티를 들어온 순서대로 처리합니다. BehaviorAgent 가 하나라도 있는 동안 삽니다.
        /// 시계(dt 누적)·제한 시간 마감 힙(at, gen 순 최소 힙)·다음 패스로 미룬 반복도 여기.
        class BehaviorPass final : public Updatee {
        public:
            BehaviorPass() : Updatee(Duration(), PRIORITY_BEHAVIOR) {}
            Array<Entity> queue;
            Array<Entity> next;             // 다음 패스에 이어 갈 반복(parked)
            Array<Entity> due;              // 이번 패스에 이어 갈 것(next 와 맞바꿈)
            Array<BehaviorDeadline> heap;
            uint64_t clock = 0;             // ns
            uint64_t serial = 0;            // 제한 시간 gen
        private:
            void update(Duration dt) override;
        };

        BehaviorPass* pass = nullptr;
        uint32_t agentCount = 0;      // 살아 있는 BehaviorAgent 객체 수(Manager 의 묘비 칸 포함)
        bool passRunning = false;
        uint32_t walkStamp = 0;       // 걷기마다 하나씩(0 은 건너뜀) — 반복의 자식이 이번 걷기에서 시작됐는지 가림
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

        /// n 이 NONE 이 아니면 n 으로 내려가고, NONE 이면 노드 c 가 결과 r 로 끝난 데서 올라갑니다. 잎에 들어가거나 트리가 끝나거나
        /// 반복을 다음 패스로 미루면 멈춤. 부르는 쪽이 last.from·last.status 를 먼저 적어 둡니다. 잎에 들어갈 때 onEnter 가 마지막 일입니다.
        static void walk(const Agent& a, const Entity& e, uint32_t n, uint32_t c, BehaviorStatus r) {
            using K = BehaviorTree::Kind;
            const BehaviorTree& t = *a->board.tree;
            if (++walkStamp == 0) { walkStamp = 1; }
            const uint64_t stamp = uint64_t(walkStamp) << 32;   // 반복 칸 = stamp | 지난 횟수
            for (;;) {
                if (n != BehaviorTree::NONE) {
                    const BehaviorTree::Node& d = t.nodes[n];
                    switch (d.kind) {
                    case K::LEAF:
                        a->active = n;
                        a->last.to = n;
                        ++a->transitions;
                        d.leaf->enter(e);
                        return;
                    case K::CONDITION:
                        r = d.condition(e, a->board) ? BehaviorStatus::SUCCESS : BehaviorStatus::FAILURE;
                        c = n;
                        n = BehaviorTree::NONE;
                        continue;
                    case K::SEQUENCE:
                    case K::SELECTOR:
                    case K::RANDOM_SEQUENCE:
                    case K::RANDOM_SELECTOR:
                        if (n + 1 == d.end) {   // 빈 순차는 성공, 빈 선택은 실패
                            r = (d.kind == K::SEQUENCE || d.kind == K::RANDOM_SEQUENCE) ? BehaviorStatus::SUCCESS : BehaviorStatus::FAILURE;
                            c = n;
                            n = BehaviorTree::NONE;
                            continue;
                        }
                        if (d.kind == K::RANDOM_SEQUENCE || d.kind == K::RANDOM_SELECTOR) {
                            // 칸 [0] = 자식 수 << 32 | 지금 자리, [1..k] = 섞인 자식 노드. 가중치 비례로 앞자리부터 뽑음(비복원).
                            uint64_t* o = &a->nodeState[d.state];
                            uint32_t k = 0;
                            uint64_t total = 0;
                            for (uint32_t ch = n + 1; ch < d.end; ch = t.nodes[ch].end) {
                                o[1 + k++] = ch;
                                total += t.nodes[ch].weight;
                            }
                            for (uint32_t i = 0; i + 1 < k; ++i) {
                                uint32_t x = a->rng.below(uint32_t(total));
                                uint32_t j = i;
                                for (;; ++j) {
                                    const uint32_t w = t.nodes[uint32_t(o[1 + j])].weight;
                                    if (x < w) { break; }
                                    x -= w;
                                }
                                const uint64_t pick = o[1 + j];
                                o[1 + j] = o[1 + i];
                                o[1 + i] = pick;
                                total -= t.nodes[uint32_t(pick)].weight;
                            }
                            o[0] = uint64_t(k) << 32;
                            n = uint32_t(o[1]);
                            continue;
                        }
                        n = n + 1;
                        continue;
                    case K::REPEAT:
                    case K::RETRY:
                        a->nodeState[d.state] = stamp;   // 지난 횟수 0, 이번 걷기에서 시작
                        n = n + 1;
                        continue;
                    case K::COOLDOWN:
                        if (pass->clock < a->nodeState[d.state]) {
                            r = BehaviorStatus::FAILURE;
                            c = n;
                            n = BehaviorTree::NONE;
                            continue;
                        }
                        n = n + 1;
                        continue;
                    case K::TIMEOUT: {
                        const uint64_t gen = ++pass->serial;
                        a->nodeState[d.state] = gen;
                        // 최소 힙에 넣기(at, gen 순)
                        Array<BehaviorDeadline>& h = pass->heap;
                        h.pushBack(BehaviorDeadline{ pass->clock + d.param, gen, e, n });
                        size_t i = h.size() - 1;
                        while (i > 0) {
                            const size_t up = (i - 1) / 2;
                            if (h[up].at < h[i].at || (h[up].at == h[i].at && h[up].gen < h[i].gen)) { break; }
                            BehaviorDeadline tmp = static_cast<BehaviorDeadline&&>(h[up]);
                            h[up] = static_cast<BehaviorDeadline&&>(h[i]);
                            h[i] = static_cast<BehaviorDeadline&&>(tmp);
                            i = up;
                        }
                        n = n + 1;
                        continue;
                    }
                    case K::INVERT:
                    case K::SUCCEED:
                    case K::FAIL:
                        n = n + 1;
                        continue;
                    }
                }
                const uint32_t p = t.nodes[c].parent;
                if (p == BehaviorTree::NONE) {
                    a->active = BehaviorTree::NONE;
                    a->outcome = r;
                    a->last.to = BehaviorTree::NONE;
                    ++a->transitions;
                    return;
                }
                const BehaviorTree::Node& pd = t.nodes[p];
                switch (pd.kind) {
                case K::SEQUENCE:
                case K::SELECTOR: {
                    const bool onward = (pd.kind == K::SEQUENCE && r == BehaviorStatus::SUCCESS)
                                     || (pd.kind == K::SELECTOR && r == BehaviorStatus::FAILURE);
                    if (onward && t.nodes[c].end != pd.end) {
                        n = t.nodes[c].end;
                        continue;
                    }
                    break;   // 순차의 실패·끝까지 성공, 선택의 성공·끝까지 실패는 r 그대로 올라감
                }
                case K::RANDOM_SEQUENCE:
                case K::RANDOM_SELECTOR: {
                    const bool onward = (pd.kind == K::RANDOM_SEQUENCE && r == BehaviorStatus::SUCCESS)
                                     || (pd.kind == K::RANDOM_SELECTOR && r == BehaviorStatus::FAILURE);
                    uint64_t* o = &a->nodeState[pd.state];
                    const uint32_t at = uint32_t(o[0]) + 1;
                    if (onward && at < uint32_t(o[0] >> 32)) {
                        o[0] = (o[0] & 0xFFFFFFFF00000000ull) | at;
                        n = uint32_t(o[1 + at]);
                        continue;
                    }
                    break;
                }
                case K::INVERT:
                    if (r == BehaviorStatus::SUCCESS) { r = BehaviorStatus::FAILURE; }
                    else if (r == BehaviorStatus::FAILURE) { r = BehaviorStatus::SUCCESS; }
                    break;
                case K::SUCCEED:
                    r = BehaviorStatus::SUCCESS;
                    break;
                case K::FAIL:
                    r = BehaviorStatus::FAILURE;
                    break;
                case K::REPEAT:
                case K::RETRY: {
                    const BehaviorStatus again = pd.kind == K::REPEAT ? BehaviorStatus::SUCCESS : BehaviorStatus::FAILURE;
                    if (r != again) { break; }
                    uint64_t& rs = a->nodeState[pd.state];
                    const uint32_t count = uint32_t(rs) + 1;
                    if (pd.param != 0 && count >= pd.param) { break; }   // N 번 다 함 — 마지막 결과 그대로
                    if ((rs & 0xFFFFFFFF00000000ull) == stamp) {
                        // 자식이 이번 걷기에서 시작해 잎 없이 끝남 — 다음 회는 다음 패스로
                        a->parked = p;
                        if (!a->parkQueued) {
                            a->parkQueued = true;
                            pass->next.pushBack(e);
                        }
                        return;
                    }
                    rs = stamp | count;
                    n = p + 1;
                    continue;
                }
                case K::TIMEOUT:
                    a->nodeState[pd.state] = 0;   // 제때 끝남 — 마감 무효
                    break;
                case K::COOLDOWN:
                    a->nodeState[pd.state] = pass->clock + pd.param;
                    break;
                case K::CONDITION:
                case K::LEAF:
                    break;
                }
                c = p;
            }
        }

        static void process(const Entity& e) {
            using K = BehaviorTree::Kind;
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
            if (!a->board.tree) { return; }
            const BehaviorTree& t = *a->board.tree;

            // 중단 자리: target 에서 FAILURE 로 올라가거나(descend 거짓) target 으로 내려감. top 까지(포함) 경로의 장식자를 끝난 것으로.
            uint32_t target = BehaviorTree::NONE;
            uint32_t top = BehaviorTree::NONE;
            bool descend = false;
            const uint32_t pos = a->active != BehaviorTree::NONE ? a->active : a->parked;

            // 제한 시간 만료 — 그 노드가 아직 그 회(gen)이고 지금 자리가 그 서브트리 안일 때만
            if (a->expired != BehaviorTree::NONE) {
                const uint32_t x = a->expired;
                const uint64_t g = a->expiredGen;
                a->expired = BehaviorTree::NONE;
                if (pos != BehaviorTree::NONE && x < t.nodes.size() && t.nodes[x].kind == K::TIMEOUT
                    && a->nodeState[t.nodes[x].state] == g && pos > x && pos < t.nodes[x].end) {
                    target = x;
                    top = x;
                }
            }

            // 감시 중단: 뿌리부터 지금 자리까지의 경로
            const bool watch = a->board.watchDirty;
            a->board.watchDirty = false;
            if (target == BehaviorTree::NONE && watch && pos != BehaviorTree::NONE) {
                uint32_t path[BehaviorTree::MAX_DEPTH];
                uint32_t depth = 0;
                for (uint32_t k = pos; k != BehaviorTree::NONE; k = t.nodes[k].parent) { path[depth++] = k; }
                for (uint32_t i = depth - 1; i > 0 && target == BehaviorTree::NONE; --i) {
                    const uint32_t p = path[i];
                    const uint32_t onPath = path[i - 1];
                    const K pk = t.nodes[p].kind;
                    for (uint32_t c = p + 1; c < onPath; c = t.nodes[c].end) {
                        const BehaviorTree::Node& cn = t.nodes[c];
                        if (pk == K::SEQUENCE) {
                            // 지키는 조건이 거짓이 됨 → 그 조건에서 FAILURE 로 올라감
                            if (cn.kind != K::CONDITION || cn.watchCount == 0) { continue; }
                            if (cn.condition(e, a->board)) { continue; }
                            target = c;
                            top = onPath;
                            break;
                        }
                        if (pk == K::SELECTOR) {
                            // 더 우선인 가지의 감시 조건이 참이 됨 → 그 가지부터 다시
                            uint32_t g = BehaviorTree::NONE;
                            if (cn.kind == K::CONDITION) { g = c; }
                            if (cn.kind == K::SEQUENCE && c + 1 < cn.end && t.nodes[c + 1].kind == K::CONDITION) { g = c + 1; }
                            if (g == BehaviorTree::NONE || t.nodes[g].watchCount == 0) { continue; }
                            if (!t.nodes[g].condition(e, a->board)) { continue; }
                            target = c;
                            top = onPath;
                            descend = true;
                            break;
                        }
                    }
                }
            }
            if (target == BehaviorTree::NONE) { return; }

            // 지금 자리부터 top 까지 — 중단된 재사용 대기는 지금부터 대기, 제한 시간은 마감 무효
            for (uint32_t k = pos;; k = t.nodes[k].parent) {
                const BehaviorTree::Node& kn = t.nodes[k];
                if (kn.kind == K::COOLDOWN) { a->nodeState[kn.state] = pass->clock + kn.param; }
                else if (kn.kind == K::TIMEOUT) { a->nodeState[kn.state] = 0; }
                if (k == top) { break; }
            }
            a->parked = BehaviorTree::NONE;
            const uint32_t leaf = a->active;
            if (leaf != BehaviorTree::NONE) {
                a->active = BehaviorTree::NONE;
                a->last.from = leaf;
                a->last.status = BehaviorStatus::ABORTED;
                t.nodes[leaf].leaf->exit(e, BehaviorStatus::ABORTED);
                if (!a || a->board.tree != &t || a->active != BehaviorTree::NONE) { return; }
            }
            if (descend) { walk(a, e, target, BehaviorTree::NONE, BehaviorStatus::RUNNING); }
            else { walk(a, e, BehaviorTree::NONE, target, BehaviorStatus::FAILURE); }
        }

        /// BT 패스 한 번(BehaviorPass::update 의 몸 — 에이전트 내부에 닿으려고 여기).
        static void passUpdate(Duration dt) {
            passRunning = true;
            pass->clock += uint64_t(dt.nanoseconds());
            // 만료된 제한 시간 → 에이전트에 적고 목록에. 같은 에이전트에 여럿이면 바깥(번호가 작은) 것.
            while (!pass->heap.empty() && pass->heap[0].at <= pass->clock) {
                const BehaviorDeadline d = pass->heap[0];
                BehaviorDeadline last = static_cast<BehaviorDeadline&&>(pass->heap.back());
                pass->heap.popBack();
                if (!pass->heap.empty()) {
                    const size_t n = pass->heap.size();
                    size_t i = 0;
                    for (;;) {
                        size_t m = 2 * i + 1;
                        if (m >= n) { break; }
                        if (m + 1 < n && (pass->heap[m + 1].at < pass->heap[m].at || (pass->heap[m + 1].at == pass->heap[m].at && pass->heap[m + 1].gen < pass->heap[m].gen))) { ++m; }
                        if (last.at < pass->heap[m].at || (last.at == pass->heap[m].at && last.gen < pass->heap[m].gen)) { break; }
                        pass->heap[i] = static_cast<BehaviorDeadline&&>(pass->heap[m]);
                        i = m;
                    }
                    pass->heap[i] = static_cast<BehaviorDeadline&&>(last);
                }
                Pointer<BehaviorAgent> a = d.e.getComponent<BehaviorAgent>();
                if (!a || !a->board.tree || d.node >= a->board.tree->nodes.size()) { continue; }
                const BehaviorTree::Node& tn = a->board.tree->nodes[d.node];
                if (tn.kind != BehaviorTree::Kind::TIMEOUT || a->nodeState[tn.state] != d.gen) { continue; }
                if (a->expired == BehaviorTree::NONE || d.node < a->expired) {
                    a->expired = d.node;
                    a->expiredGen = d.gen;
                }
                enqueue(a->board);
            }
            pass->due.swap(pass->next);   // 지난 패스에서 미룬 반복(이번 패스에 미루는 것은 새 next 로)
            size_t i = 0;
            for (; i < pass->queue.size(); ++i) {   // 처리 중 새로 오른 것도 이번에
                const Entity e = pass->queue[i];
                process(e);
            }
            // 지난 패스에서 미룬 반복을 잇기(여기서 또 미루면 next 로 — 다음 패스). 만료·감시 중단이 먼저 처리돼 parked 가 풀렸으면 건너뜀.
            for (size_t k = 0; k < pass->due.size(); ++k) {
                const Entity e = pass->due[k];
                Pointer<BehaviorAgent> a = e.getComponent<BehaviorAgent>();
                if (!a) { continue; }
                a->parkQueued = false;
                const uint32_t p = a->parked;
                if (p == BehaviorTree::NONE || !e.isAlive()) { continue; }
                a->parked = BehaviorTree::NONE;
                const BehaviorStatus again = a->board.tree->nodes[p].kind == BehaviorTree::Kind::REPEAT ? BehaviorStatus::SUCCESS : BehaviorStatus::FAILURE;
                walk(a, e, BehaviorTree::NONE, p + 1, again);
            }
            pass->due.clear();
            for (; i < pass->queue.size(); ++i) {   // 잇는 중 onEnter 가 감시 칸을 쓴 것
                const Entity e = pass->queue[i];
                process(e);
            }
            pass->queue.clear();
            passRunning = false;
        }
    };

    namespace {
        void BehaviorPass::update(Duration dt) {
            BehaviorPassAccess::passUpdate(dt);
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
        : board(static_cast<Blackboard&&>(o.board)), active(o.active), outcome(o.outcome), done(o.done), last(o.last), transitions(o.transitions)
        , nodeState(static_cast<Array<uint64_t>&&>(o.nodeState)), rng(o.rng), parked(o.parked), expired(o.expired), expiredGen(o.expiredGen), parkQueued(o.parkQueued) {
        ++agentCount;
    }

    BehaviorAgent& BehaviorAgent::operator=(BehaviorAgent&& o) noexcept {
        board = static_cast<Blackboard&&>(o.board);
        active = o.active;
        outcome = o.outcome;
        done = o.done;
        last = o.last;
        transitions = o.transitions;
        nodeState = static_cast<Array<uint64_t>&&>(o.nodeState);
        rng = o.rng;
        parked = o.parked;
        expired = o.expired;
        expiredGen = o.expiredGen;
        parkQueued = o.parkQueued;
        return *this;
    }

    void BehaviorAgent::start(const Entity& self, const BehaviorTree* tree, const Rng& random) {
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
        a->nodeState.clear();
        a->nodeState.resize(tree->stateCount, 0ull);
        a->rng = random;
        a->parked = BehaviorTree::NONE;   // parkQueued 는 그대로 — 다음 패스 목록의 항목은 parked 가 NONE 이라 건너뜀
        a->expired = BehaviorTree::NONE;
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
        parked = BehaviorTree::NONE;
        expired = BehaviorTree::NONE;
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
    // 노드를 넣는 세 곳(open·addCondition·addLeaf)이 같은 머리(뿌리 둘·깊이·가중치)를 지나고, 잎·조건·end 뒤에는 자식을 다 받은 장식자를 닫습니다.
    // openStack 에는 순차·선택(무작위 포함)과 장식자만 오릅니다. 장식자는 Kind 의 INVERT 부터 끝까지.

    void BehaviorTreeBuilder::weight(uint32_t w) {
        if (failed) { return; }
        if (w == 0 || pendingWeight != 0 || openStack.empty()) { failed = true; return; }
        const BehaviorTree::Kind pk = out.nodes[openStack.back()].kind;
        if (pk != BehaviorTree::Kind::RANDOM_SEQUENCE && pk != BehaviorTree::Kind::RANDOM_SELECTOR) { failed = true; return; }
        pendingWeight = w;
    }

    void BehaviorTreeBuilder::open(BehaviorTree::Kind kind, const char* name, uint64_t param) {
        if (failed) { return; }
        if ((!out.nodes.empty() && openStack.empty()) || openStack.size() + 1 > BehaviorTree::MAX_DEPTH) { failed = true; return; }
        const uint32_t index = uint32_t(out.nodes.size());
        uint32_t state = BehaviorTree::NONE;
        if (kind == BehaviorTree::Kind::REPEAT || kind == BehaviorTree::Kind::RETRY || kind == BehaviorTree::Kind::TIMEOUT || kind == BehaviorTree::Kind::COOLDOWN) {
            state = out.stateCount++;
        }
        out.nodes.pushBack(BehaviorTree::Node{ kind, openStack.empty() ? BehaviorTree::NONE : openStack.back(), 0, 0, 0, nullptr, nullptr, name,
                                                param, pendingWeight ? pendingWeight : 1u, state });
        pendingWeight = 0;
        openStack.pushBack(index);
    }

    void BehaviorTreeBuilder::end() {
        if (failed) { return; }
        if (openStack.empty() || out.nodes[openStack.back()].kind >= BehaviorTree::Kind::INVERT || pendingWeight != 0) { failed = true; return; }
        const uint32_t n = openStack.back();
        out.nodes[n].end = uint32_t(out.nodes.size());
        openStack.popBack();
        if (out.nodes[n].kind == BehaviorTree::Kind::RANDOM_SEQUENCE || out.nodes[n].kind == BehaviorTree::Kind::RANDOM_SELECTOR) {
            // 칸 1 + 자식 수. 가중치 합은 Rng::below 에 들어가므로 32 비트 안.
            uint32_t k = 0;
            uint64_t total = 0;
            for (uint32_t c = n + 1; c < out.nodes[n].end; c = out.nodes[c].end) { ++k; total += out.nodes[c].weight; }
            if (total > UINT32_MAX) { failed = true; return; }
            out.nodes[n].state = out.stateCount;
            out.stateCount += 1 + k;
        }
        while (!openStack.empty() && out.nodes[openStack.back()].kind >= BehaviorTree::Kind::INVERT) {   // 자식을 다 받은 장식자
            out.nodes[openStack.back()].end = uint32_t(out.nodes.size());
            openStack.popBack();
        }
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
                                                index + 1, first, count, nullptr, fn, name, 0, pendingWeight ? pendingWeight : 1u, BehaviorTree::NONE });
        pendingWeight = 0;
        while (!openStack.empty() && out.nodes[openStack.back()].kind >= BehaviorTree::Kind::INVERT) {
            out.nodes[openStack.back()].end = uint32_t(out.nodes.size());
            openStack.popBack();
        }
    }

    void BehaviorTreeBuilder::addLeaf(const detail::BehaviorLeafOps* ops, const char* name) {
        if (failed) { return; }
        if ((!out.nodes.empty() && openStack.empty()) || openStack.size() + 1 > BehaviorTree::MAX_DEPTH) { failed = true; return; }
        const uint32_t index = uint32_t(out.nodes.size());
        out.nodes.pushBack(BehaviorTree::Node{ BehaviorTree::Kind::LEAF, openStack.empty() ? BehaviorTree::NONE : openStack.back(),
                                                index + 1, 0, 0, ops, nullptr, name, 0, pendingWeight ? pendingWeight : 1u, BehaviorTree::NONE });
        pendingWeight = 0;
        while (!openStack.empty() && out.nodes[openStack.back()].kind >= BehaviorTree::Kind::INVERT) {
            out.nodes[openStack.back()].end = uint32_t(out.nodes.size());
            openStack.popBack();
        }
    }

    bool BehaviorTreeBuilder::build(BehaviorTree* tree) {
        const bool ok = !failed && !out.nodes.empty() && openStack.empty() && pendingWeight == 0;
        if (ok) { *tree = static_cast<BehaviorTree&&>(out); }
        out = BehaviorTree();
        openStack.clear();
        pendingWeight = 0;
        failed = false;
        return ok;
    }
}
