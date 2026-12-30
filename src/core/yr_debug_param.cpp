#include "yr_debug_param.h"

#if YR_DEBUG_PARAM

#include <new>

#include "yr_algorithm.h"
#include "yr_array.h"
#include "yr_log.h"
#include "yr_map.h"
#include "yr_update.h"
#include "yr_update_priority.h"

namespace yr {

    namespace {

        /// 값 하나(늘 힙, 값 타입의 정렬로). 소유는 이동만.
        struct Value {
            const detail::DebugParamOps* ops = nullptr;
            void* p = nullptr;

            Value() = default;
            Value(const detail::DebugParamOps* o, const void* src) : ops(o) {
                p = ::operator new(o->size, std::align_val_t(o->align));
                o->construct(p, src);
            }
            Value(const Value&) = delete;
            Value& operator=(const Value&) = delete;
            Value(Value&& o) noexcept : ops(o.ops), p(o.p) { o.p = nullptr; }
            Value& operator=(Value&& o) noexcept {
                if (this != &o) {
                    reset();
                    ops = o.ops;
                    p = o.p;
                    o.p = nullptr;
                }
                return *this;
            }
            ~Value() { reset(); }
            void reset() {
                if (p) {
                    ops->destroy(p);
                    ::operator delete(p, std::align_val_t(ops->align));
                    p = nullptr;
                }
            }
        };

        struct Entry {
            /// 보이는 기술(범위 밖 열거형이면 kind 가 INPUT 으로 내려감).
            detail::DebugParamDesc desc{};
            /// 등록할 때 청한 UI 유형(뒤 부름과 견줌).
            UiHintKind askedKind = UiHintKind::DEFAULT;
            int order = 0;
            uint32_t triggers = 0;
            /// 같은 어긋남을 매 프레임 알리지 않으려고(첫 번만).
            bool typeAlerted = false;
            bool kindAlerted = false;
            Value value;
            /// 잠금(spec-27 — UI 몫). 값 하나 잠금은 열거형 값마다.
            bool locked = false;
            String lockReason;
            struct OptionLock { int64_t value; String reason; };
            Array<OptionLock> optionLocks;
        };

        struct Callback {
            Path key;
            /// drop 되면 비움(티켓은 남음).
            Function<void(const void*)> fn;
            Callback(Path k, Function<void(const void*)> f) : key(static_cast<Path&&>(k)), fn(static_cast<Function<void(const void*)>&&>(f)) {}
        };

        struct Request {
            Path key;
            size_t type = 0;
            bool trigger = false;
            Value value;
        };

        class Applier final : public Updatee {
        public:
            Applier() : Updatee(Duration::zero(), PRIORITY_DEBUG_PARAM) {}

        private:
            void update(Duration) override { DebugParam::applyRequests(); }
        };

        /// 표(프로그램에 하나). 프로그램 끝까지 지우지 않습니다 — 정적 소멸 순서와 상관없이 티켓·콜백이 안전하게.
        class Table {
        public:
            Map<Path, Entry> entries;
            Map<Path, int> groupOrders;
            TicketVector<Callback> callbacks;
            Array<Request> requests;
            uint64_t revision = 0;
            Applier* applier = nullptr;

            /// 키 검사(spec-11 Q6): 빈 경로·빈 성분·'.'·'..'·절대·드라이브 거절.
            bool checkKey(const Path& path, const char* what) const {
                bool ok = !path.empty() && !path.hasRootName() && !path.hasRootDirectory();
                for (StringView c : path) {
                    if (c.empty() || c == "." || c == "..") { ok = false; }
                }
                (void)what;   // 로그를 끈 빌드는 알림 글이 비어 쓰이지 않음
                if (!ok) { YR_DEBUG_ALERT("DebugParam", what, ": 쓸 수 없는 키(빈 성분·.·..·절대·드라이브)", path.view()); }
                return ok;
            }

            void ensureApplier() {
                if (!applier) { applier = new Applier(); }
            }

            /// key 와 같은 경로에 걸린 콜백을 부릅니다. 콜백이 표를 바꿀 수 있어 부를 때마다 값을 다시 찾습니다.
            void fire(const Path& key) {
                callbacks.forEach([&](Callback& c) {
                    if (!c.fn || c.key != key) { return; }
                    const Entry* e = entries.find(key);
                    if (!e) { return; }
                    // 콜백이 자기를 drop·해지해도 부르는 동안 함수가 살아 있게 복사해서 부름.
                    const Function<void(const void*)> f = c.fn;
                    f(e->value.p);
                });
            }
        };

        Table& table() {
            static Table* t = new Table();
            return *t;
        }
    }

    const void* DebugParam::acquire(const Path& path, const detail::DebugParamDesc& desc, const void* def, int order) {
        Table& t = table();
        if (!t.checkKey(path, "get·set·트리거")) { return nullptr; }
        Pair<Entry*, bool> got = t.entries.tryEmplace(path.clone());
        Entry& e = *got.first;
        if (got.second) {
            e.desc = desc;
            e.askedKind = desc.kind;
            e.order = order == ORDER_KEEP ? 0 : order;
            e.value = Value(desc.ops, def);
            if (desc.kind == UiHintKind::DROPDOWN) {
                // 이름 표에 기본값이 없으면(magic_enum 범위 밖 등) 숫자 입력으로 내림(Q10).
                const int64_t v = desc.ops->enumGet(def);
                bool found = false;
                for (uint32_t i = 0; i < desc.enumCount; ++i) {
                    if (desc.enumNames[i].value == v) { found = true; }
                }
                if (!found) {
                    YR_DEBUG_ALERT("DebugParam: 열거형 이름 표에 기본값이 없음(범위 밖?) — 숫자 입력으로 내림", path.view(), v);
                    e.desc.kind = UiHintKind::INPUT;
                }
            }
            ++t.revision;
            return e.value.p;
        }
        if (e.desc.type != desc.type) {
            if (!e.typeAlerted) {
                e.typeAlerted = true;
                YR_DEBUG_ALERT("DebugParam: 같은 경로를 다른 타입으로 청함 — 기본값을 돌려줌(등록 값은 그대로)", path.view());
            }
            return nullptr;
        }
        if (e.askedKind != desc.kind && !e.kindAlerted) {
            e.kindAlerted = true;
            YR_DEBUG_ALERT("DebugParam: 같은 경로에 UI 유형만 다름 — 처음 것을 따름", path.view());
        }
        if (order != ORDER_KEEP && order != e.order) {
            e.order = order;
            ++t.revision;
        }
        return e.value.p;
    }

    void DebugParam::lock(const Path& path, StringView reason) {
        Entry* e = table().entries.find(path);
        if (!e) { YR_DEBUG_ALERT("DebugParam::lock: 등록되지 않은 경로", path.view()); return; }
        e->locked = true;
        e->lockReason = String(reason);
    }

    void DebugParam::unlock(const Path& path) {
        Entry* e = table().entries.find(path);
        if (!e) { return; }
        e->locked = false;
        e->lockReason.clear();
    }

    void DebugParam::lockOptionValue(const Path& path, int64_t value, StringView reason) {
        Entry* e = table().entries.find(path);
        if (!e) { YR_DEBUG_ALERT("DebugParam::lockOption: 등록되지 않은 경로", path.view()); return; }
        if (!e->desc.ops->enumGet) { YR_DEBUG_ALERT("DebugParam::lockOption: 열거형 항목이 아님", path.view()); return; }
        for (Entry::OptionLock& o : e->optionLocks) {
            if (o.value == value) {
                o.reason = String(reason);
                return;
            }
        }
        e->optionLocks.pushBack({ value, String(reason) });
    }

    void DebugParam::unlockOptionValue(const Path& path, int64_t value) {
        Entry* e = table().entries.find(path);
        if (!e) { return; }
        for (size_t i = 0; i < e->optionLocks.size(); ++i) {
            if (e->optionLocks[i].value == value) {
                e->optionLocks.erase(e->optionLocks.begin() + i);
                return;
            }
        }
    }

    bool DebugParam::locked(const Path& path, StringView* reason) {
        const Entry* e = table().entries.find(path);
        if (!e || !e->locked) { return false; }
        *reason = e->lockReason.view();
        return true;
    }

    bool DebugParam::optionLocked(const Path& path, int64_t value, StringView* reason) {
        const Entry* e = table().entries.find(path);
        if (!e) { return false; }
        for (const Entry::OptionLock& o : e->optionLocks) {
            if (o.value == value) {
                *reason = o.reason.view();
                return true;
            }
        }
        return false;
    }

    UniqueTicket DebugParam::addCallback(const Path& path, Function<void(const void*)> fn) {
        return table().callbacks.emplace(path.clone(), static_cast<Function<void(const void*)>&&>(fn));
    }

    bool DebugParam::popTrigger(const Path& path, int order) {
        const detail::DebugParamDesc d = detail::debugParamDesc<UiTriggerValue, UiTrigger>();
        const UiTriggerValue none{};
        if (!acquire(path, d, &none, order)) { return false; }
        Entry* e = table().entries.find(path);
        if (e->triggers == 0) { return false; }
        --e->triggers;
        return true;
    }

    void DebugParam::pushTrigger(const Path& path) {
        const detail::DebugParamDesc d = detail::debugParamDesc<UiTriggerValue, UiTrigger>();
        const UiTriggerValue none{};
        if (!acquire(path, d, &none, ORDER_KEEP)) { return; }
        ++table().entries.find(path)->triggers;
    }

    void DebugParam::drop(const Path& path) {
        Table& t = table();
        if (!t.checkKey(path, "drop")) { return; }
        bool changed = false;
        for (auto it = t.entries.lowerBound(path); it != t.entries.end() && path.isPrefixOf(it->first);) {
            it = t.entries.erase(it);
            changed = true;
        }
        for (auto it = t.groupOrders.lowerBound(path); it != t.groupOrders.end() && path.isPrefixOf(it->first);) {
            it = t.groupOrders.erase(it);
            changed = true;
        }
        t.callbacks.forEach([&](Callback& c) {
            if (path.isPrefixOf(c.key)) { c.fn = nullptr; }
        });
        if (changed) { ++t.revision; }
    }

    void DebugParam::setGroupOrder(const Path& group, int order) {
        Table& t = table();
        if (!t.checkKey(group, "setGroupOrder")) { return; }
        if (order == ORDER_KEEP) {
            YR_DEBUG_ALERT("DebugParam::setGroupOrder: ORDER_KEEP 은 받지 않음(숫자만)", group.view());
            return;
        }
        Pair<int*, bool> got = t.groupOrders.tryEmplace(group.clone(), order);
        if (got.second || *got.first != order) {
            *got.first = order;
            ++t.revision;
        }
    }

    void DebugParam::requestValue(const Path& path, size_t type, const detail::DebugParamOps* ops, const void* v) {
        Table& t = table();
        t.ensureApplier();
        Request r;
        r.key = path.clone();
        r.type = type;
        r.value = Value(ops, v);
        t.requests.pushBack(static_cast<Request&&>(r));
    }

    void DebugParam::requestTrigger(const Path& path) {
        Table& t = table();
        t.ensureApplier();
        Request r;
        r.key = path.clone();
        r.trigger = true;
        t.requests.pushBack(static_cast<Request&&>(r));
    }

    void DebugParam::applyRequests() {
        Table& t = table();
        // 반영 중(콜백 안)에 들어온 바꾸기는 다음 프레임으로.
        Array<Request> now = static_cast<Array<Request>&&>(t.requests);
        t.requests = Array<Request>();
        for (Request& r : now) {
            Entry* e = t.entries.find(r.key);
            // 그사이 drop 된 경로(UI 가 지운 묶음을 눌렀던 것 등)는 무해하게 버림.
            if (!e) { continue; }
            if (r.trigger) {
                if (e->desc.type != typeId<UiTriggerValue>()) {
                    YR_DEBUG_ALERT("DebugParam::requestTrigger: 트리거가 아닌 경로", r.key.view());
                    continue;
                }
                ++e->triggers;
                continue;
            }
            if (e->desc.type != r.type) {
                YR_DEBUG_ALERT("DebugParam::request: 등록된 타입과 다른 값", r.key.view());
                continue;
            }
            e->desc.ops->update(e->value.p, r.value.p);
            t.fire(r.key);
        }
    }

    void DebugParam::children(const Path& parent, Array<Child>* out) {
        Table& t = table();
        out->clear();
        const size_t depth = parent.componentCount();
        for (auto it = t.entries.lowerBound(parent); it != t.entries.end() && parent.isPrefixOf(it->first); ++it) {
            const Path& key = it->first;
            const size_t n = key.componentCount();
            if (n <= depth) { continue; }
            Path::Iterator c = key.begin();
            for (size_t i = 0; i < depth; ++i) { ++c; }
            const StringView name = *c;
            const Entry& e = it->second;
            if (n == depth + 1) {
                out->pushBack(Child{ name, false, e.order, &e.desc, e.value.p, e.triggers });
                continue;
            }
            // 묶음: 정렬 맵에서 같은 이름 자손은 붙어 오므로 바로 앞 묶음과 같으면 order 만 모음.
            if (!out->empty() && out->back().group && out->back().name == name) {
                if (e.order < out->back().order) { out->back().order = e.order; }
                continue;
            }
            out->pushBack(Child{ name, true, e.order, nullptr, nullptr, 0 });
        }
        // 묶음 우선도를 정한 것은 그 값으로.
        for (Child& ch : *out) {
            if (!ch.group) { continue; }
            const Path group = parent.empty() ? Path(ch.name) : parent.join(ch.name);
            if (const int* o = t.groupOrders.find(group)) { ch.order = *o; }
        }
        sort(out->begin(), out->end(), [](const Child& a, const Child& b) {
            if (a.order != b.order) { return a.order < b.order; }
            const int c = a.name.compare(b.name);
            if (c != 0) { return c < 0; }
            return !a.group && b.group;
        });
    }

    uint64_t DebugParam::revision() { return table().revision; }

    void detail::finalizeDebugParam() {
        Table& t = table();
        delete t.applier;   // 표는 남음. 다시 시작하면 다음 request 가 새로 만듦
        t.applier = nullptr;
    }

}

#endif
