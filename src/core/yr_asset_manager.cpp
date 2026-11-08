#include "yr_asset_manager.h"
#include "yr_log.h"
#include "yr_update.h"
#include "yr_update_priority.h"
#include "../platform/yr_file.h"
#include "../platform/yr_file_internal.h"

#include <algorithm>
#include <map>

// 관리자 몸통. 상태(표·주문)는 관리자 스레드에서만 고칩니다. 작업 스레드의 work 는 붙잡은 값(로더·타입·경로·바이트)만 만지고
// 결과를 힙의 StageResult 로 넘기며, 단계 넘기기는 작업 풀의 완료 콜백(관리자 스레드, pump·wait 안)에서 합니다.
//
// 기록(Record)의 수명:
//   표(records)에 있는 것 = 불러오는 중이거나 READY(약한 기록). 실패·버림이 정해지면 표에서 빼 무덤(graveyard)으로 옮기고,
//   그 기록의 work 가 남아 있으면 완료 콜백이 결과를 버린 뒤 치웁니다. 그래서 같은 식별자를 다시 청하면 새 기록이 생깁니다.

namespace yr::detail {

    namespace {
        constexpr uint32_t STATUS_WAITING = 1;
        constexpr uint32_t STATUS_RECEIVED = 2;
        constexpr uint32_t STATUS_FAILED = 3;
    }

    struct AssetManagerCore::Impl {
        struct Record;

        /// work 의 결과(작업 스레드 → 관리자 스레드).
        struct StageResult {
            AssetLoadResult result = AssetLoadResult::OK;
            uint32_t detail = 0;
            std::vector<uint8_t> bytes;
            std::vector<AssetId> deps;
            ErasedStaged* staged = nullptr;
        };

        struct Order {
            AssetOrder id = 0;
            Record* rec = nullptr;           // 기다리는 기록(끝나면 nullptr)
            Deliver deliver;
            ReceiptState* receipt = nullptr;
            bool hasDeadline = false;
            AssetDeadline deadline{};
            int64_t frameAt = 0;
            std::chrono::nanoseconds timeAt{};
            bool complete = false;           // 결과가 정해짐(아직 안 넣음)
            ErasedRef* ref = nullptr;
            AssetLoadResult result = AssetLoadResult::OK;
            uint32_t detail = 0;
            ~Order() { delete ref; }
        };

        struct Record {
            AssetType type{};
            std::string path;
            ErasedLoader* loader = nullptr;
            bool ready = false;              // 만들어 냄(약한 기록만 들고 있음)
            bool terminated = false;         // 실패·버림으로 무덤에 감
            ThreadPool::Ticket ticket = 0;   // 남은 work
            ErasedStaged* staged = nullptr;
            bool decoded = false;
            std::vector<AssetId> depIds;
            std::vector<Record*> depRecs;    // 아직 안 끝난 의존(끝나면 nullptr)
            std::vector<ErasedRef*> depRefs; // 끝난 의존의 핸들
            uint32_t pendingDeps = 0;
            std::vector<std::pair<Record*, size_t>> dependents;   // 이 기록을 기다리는 (기록, 의존 번호)
            std::vector<Order*> orders;
            ErasedWeak* weak = nullptr;
            ~Record() {
                delete staged;
                for (ErasedRef* r : depRefs) { delete r; }
                delete weak;
            }
        };

        class Pump final : public Updatee {
        public:
            explicit Pump(Impl* impl) : Updatee(std::chrono::nanoseconds::zero(), PRIORITY_ASSET), impl(impl) {}
        private:
            void update(std::chrono::nanoseconds) override {
                ++impl->frame;
                impl->core->pump();
                if (impl->idle()) {
                    impl->pumpTask = nullptr;
                    delete this;   // 자기 update 안의 파괴는 안전(설계 01)
                }
            }
            Impl* impl;
        };

        class Watcher final : public Updatee {
        public:
            Watcher(Impl* impl, int priority) : Updatee(std::chrono::nanoseconds::zero(), priority), impl(impl), priority(priority) {}
        private:
            void update(std::chrono::nanoseconds) override {
                if (!impl->checkDeadlines(priority)) {
                    impl->watchers.erase(priority);
                    delete this;
                }
            }
            Impl* impl;
            int priority;
        };

        AssetManagerCore* core;
        ThreadPool pool;
        std::vector<std::pair<AssetType, ErasedLoader*>> loaders;   // 등록된 로더(T 마다 하나)
        std::vector<ErasedLoader*> retiredLoaders;   // 바꾼 로더(불러오는 중인 기록이 아직 가리킬 수 있음)
        std::map<std::pair<uint32_t, std::string>, std::unique_ptr<Record>> records;
        std::vector<std::unique_ptr<Record>> graveyard;
        std::map<AssetOrder, std::unique_ptr<Order>> orders;
        std::vector<AssetOrder> deliverable;         // 결과가 정해진 주문(정해진 순서)
        AssetOrder nextOrder = 1;
        int64_t frame = 0;
        Pump* pumpTask = nullptr;
        std::map<int, Watcher*> watchers;
        bool shutting = false;

        Impl(AssetManagerCore* core, uint32_t threads) : core(core), pool(threads) {}

        static std::string fold(const std::string& s) {
            std::string r = s;
            for (char& c : r) {
                if (c >= 'A' && c <= 'Z') { c = static_cast<char>(c - 'A' + 'a'); }
            }
            return r;
        }

        ErasedLoader* loaderOf(const void* key) const {
            for (const auto& [t, l] : loaders) {
                if (l->key == key) { return l; }
            }
            return nullptr;
        }

        /// 의존에 쓸 로더: 그 타입의 로더가 꼭 하나일 때만.
        ErasedLoader* onlyLoaderOf(AssetType type) const {
            ErasedLoader* found = nullptr;
            for (const auto& [t, l] : loaders) {
                if (t != type) { continue; }
                if (found) { return nullptr; }
                found = l;
            }
            return found;
        }

        bool idle() const {
            if (!orders.empty() || !graveyard.empty()) { return false; }
            for (const auto& kv : records) {
                if (!kv.second->ready) { return false; }
            }
            return true;
        }

        void ensurePump() {
            if (!pumpTask && !shutting) { pumpTask = new Pump(this); }
        }

        // ------------------------------------------------------------ 주문 끝내기

        void complete(Order* o, ErasedRef* ref, AssetLoadResult r, uint32_t detail) {
            o->complete = true;
            o->rec = nullptr;
            o->ref = ref;
            o->result = r;
            o->detail = detail;
            deliverable.push_back(o->id);
        }

        /// 주문 하나를 넣습니다(콜백을 부르거나 자리를 채움). 표에서 빼고 부릅니다(콜백 안에서 관리자를 다시 불러도 됨).
        void deliver(AssetOrder id) {
            auto it = orders.find(id);
            if (it == orders.end()) { return; }
            std::unique_ptr<Order> o = std::move(it->second);
            orders.erase(it);
            if (o->receipt) {
                ReceiptState* s = o->receipt;
                s->manager = nullptr;
                s->status = o->result == AssetLoadResult::OK ? STATUS_RECEIVED : STATUS_FAILED;
                s->result = o->result;
                s->detail = o->detail;
                delete s->ref;
                s->ref = o->ref;
                o->ref = nullptr;
            }
            else if (o->deliver) {
                o->deliver(o->ref, o->result, o->detail);
            }
        }

        // ------------------------------------------------------------ 기록

        /// 기록을 표에서 빼 무덤으로. 남은 work 가 있으면 완료 콜백이 결과를 버립니다.
        void terminate(Record* rec) {
            if (rec->terminated) { return; }
            rec->terminated = true;
            delete rec->staged;
            rec->staged = nullptr;
            auto it = records.find({ uint32_t(rec->type), rec->path });
            if (it != records.end() && it->second.get() == rec) {
                graveyard.push_back(std::move(it->second));
                records.erase(it);
            }
        }

        /// 이 기록이 기다리던 의존들에서 손을 뗍니다(그 의존도 아무도 안 기다리면 버림).
        void detachFromDeps(Record* rec) {
            for (size_t i = 0; i < rec->depRecs.size(); ++i) {
                Record* d = rec->depRecs[i];
                if (!d) { continue; }
                rec->depRecs[i] = nullptr;
                auto& v = d->dependents;
                v.erase(std::remove(v.begin(), v.end(), std::make_pair(rec, i)), v.end());
                abandonIfUnused(d);
            }
            for (ErasedRef*& r : rec->depRefs) {
                delete r;
                r = nullptr;
            }
            rec->pendingDeps = 0;
        }

        void abandonIfUnused(Record* rec) {
            if (rec->terminated || rec->ready || !rec->orders.empty() || !rec->dependents.empty()) { return; }
            detachFromDeps(rec);
            terminate(rec);
        }

        void failRecord(Record* rec, AssetLoadResult r, uint32_t detail) {
            if (rec->terminated) { return; }
            std::vector<Order*> os;
            os.swap(rec->orders);
            for (Order* o : os) { complete(o, nullptr, r, detail); }
            std::vector<std::pair<Record*, size_t>> ds;
            ds.swap(rec->dependents);
            terminate(rec);   // 먼저 표에서 빼서, 아래 연쇄가 이 기록을 다시 만나도 멈추게
            for (auto& [d, i] : ds) {
                d->depRecs[i] = nullptr;
                failRecord(d, AssetLoadResult::DEPENDENCY, uint32_t(r));
            }
            detachFromDeps(rec);
        }

        void becomeReady(Record* rec, ErasedRef* ref) {
            rec->ready = true;
            rec->decoded = false;
            rec->depIds.clear();
            rec->depRecs.clear();
            rec->depRefs.clear();
            delete rec->weak;
            rec->weak = ref->weak();
            std::vector<Order*> os;
            os.swap(rec->orders);
            for (Order* o : os) { complete(o, ref->clone(), AssetLoadResult::OK, 0); }
            std::vector<std::pair<Record*, size_t>> ds;
            ds.swap(rec->dependents);
            for (auto& [d, i] : ds) {
                d->depRecs[i] = nullptr;
                d->depRefs[i] = ref->clone();
                --d->pendingDeps;
            }
            delete ref;   // 아무도 안 받았으면 여기서 내려감
            for (auto& [d, i] : ds) { tryCreate(d); }
        }

        void tryCreate(Record* rec) {
            if (rec->terminated || rec->ready || !rec->decoded || rec->pendingDeps != 0) { return; }
            uint32_t detail = 0;
            ErasedRef* ref = rec->loader->create(rec->staged, rec->depIds, rec->depRefs, &detail);
            delete rec->staged;
            rec->staged = nullptr;
            for (ErasedRef*& r : rec->depRefs) {
                delete r;
                r = nullptr;
            }
            if (!ref) {
                failRecord(rec, AssetLoadResult::DECODE, detail);
                return;
            }
            becomeReady(rec, ref);
        }

        /// from 의 아직 안 끝난 의존을 따라가 target 에 닿는가.
        static bool reaches(Record* from, Record* target, std::vector<Record*>* seen) {
            if (from == target) { return true; }
            if (std::find(seen->begin(), seen->end(), from) != seen->end()) { return false; }
            seen->push_back(from);
            for (Record* d : from->depRecs) {
                if (d && reaches(d, target, seen)) { return true; }
            }
            return false;
        }

        /// 1 단계(읽기 + 의존 목록, 의존이 없으면 디코드까지)를 넣습니다.
        void start(Record* rec) {
            ErasedLoader* loader = rec->loader;
            const AssetType type = rec->type;
            const std::string path = rec->path;
            rec->ticket = pool.post([loader, type, path]() -> variant8 {
                auto* res = new StageResult;
                if (loader->streamed) {
                    detail::setAssetReason(AssetReason::NONE);   // 로더가 읽기 전에 실패해도 이전 이유를 쓰지 않게
                    res->staged = loader->open(AssetId{ type, path }, &res->detail);
                    if (!res->staged) {
                        const AssetReason why = lastAssetReason();
                        if (why != AssetReason::NONE) {
                            res->result = AssetLoadResult::READ;
                            res->detail = uint32_t(why);
                        }
                        else { res->result = AssetLoadResult::DECODE; }
                    }
                    return variant8(static_cast<void*>(res));
                }
                res->bytes = readAsset(type, path.c_str());
                const AssetReason why = lastAssetReason();
                if (why != AssetReason::NONE) {
                    res->result = AssetLoadResult::READ;
                    res->detail = uint32_t(why);
                }
                else if (loader->hasDependencies) {
                    if (!loader->dependencies(res->bytes, &res->deps, &res->detail)) { res->result = AssetLoadResult::DECODE; }
                }
                else {
                    res->staged = loader->decode(std::move(res->bytes), &res->detail);
                    if (!res->staged) { res->result = AssetLoadResult::DECODE; }
                }
                return variant8(static_cast<void*>(res));
            }, [this, rec](variant8 v) { onStage1(rec, static_cast<StageResult*>(v.vp)); });
        }

        /// (type, 접은 경로)의 기록을 찾거나 loader 로 새로 시작합니다. READY 이고 살아 있으면 *alive 에 새 강한 참조.
        /// 그 식별자를 지금 다른 T 로 들고 있으면 nullptr.
        Record* findOrStart(AssetType type, ErasedLoader* loader, const std::string& folded, ErasedRef** alive) {
            *alive = nullptr;
            auto key = std::make_pair(uint32_t(type), folded);
            auto it = records.find(key);
            if (it != records.end()) {
                Record* rec = it->second.get();
                if (!rec->ready) { return rec->loader->key == loader->key ? rec : nullptr; }
                if (ErasedRef* r = rec->weak->lock()) {
                    if (rec->loader->key == loader->key) {
                        *alive = r;
                        return rec;
                    }
                    delete r;
                    return nullptr;
                }
                records.erase(it);   // 다 놓여 내려간 것. 새로 읽습니다.
            }
            auto owned = std::make_unique<Record>();
            Record* rec = owned.get();
            rec->type = type;
            rec->path = folded;
            rec->loader = loader;
            records.emplace(key, std::move(owned));
            start(rec);
            return rec;
        }

        void onStage1(Record* rec, StageResult* res) {
            std::unique_ptr<StageResult> hold(res);
            rec->ticket = 0;
            if (shutting || rec->terminated) {
                delete res->staged;
                return;
            }
            if (res->result != AssetLoadResult::OK) {
                delete res->staged;
                failRecord(rec, res->result, res->detail);
                return;
            }
            if (!rec->loader->hasDependencies) {
                rec->staged = res->staged;
                rec->decoded = true;
                tryCreate(rec);
                return;
            }
            // 디코드를 먼저 넣고(의존의 work 와 동시에 돌게) 의존을 청합니다.
            ErasedLoader* loader = rec->loader;
            auto* bytes = new std::vector<uint8_t>(std::move(res->bytes));
            rec->ticket = pool.post([loader, bytes]() -> variant8 {
                auto* r = new StageResult;
                std::unique_ptr<std::vector<uint8_t>> b(bytes);
                r->staged = loader->decode(std::move(*b), &r->detail);
                if (!r->staged) { r->result = AssetLoadResult::DECODE; }
                return variant8(static_cast<void*>(r));
            }, [this, rec](variant8 v) { onStage2(rec, static_cast<StageResult*>(v.vp)); });
            const size_t n = res->deps.size();
            rec->depIds = std::move(res->deps);
            rec->depRecs.assign(n, nullptr);
            rec->depRefs.assign(n, nullptr);
            for (size_t i = 0; i < n && !rec->terminated; ++i) {
                AssetId& id = rec->depIds[i];
                id.path = fold(id.path);
                if (uint32_t(id.type) >= ASSET_TYPE_COUNT) {
                    failRecord(rec, AssetLoadResult::DECODE, 0);
                    break;
                }
                ErasedLoader* depLoader = onlyLoaderOf(id.type);
                if (!depLoader) {
                    failRecord(rec, AssetLoadResult::DEPENDENCY, uint32_t(AssetLoadResult::NO_LOADER));
                    break;
                }
                ErasedRef* alive = nullptr;
                Record* d = findOrStart(id.type, depLoader, id.path, &alive);
                if (!d) {
                    failRecord(rec, AssetLoadResult::DEPENDENCY, uint32_t(AssetLoadResult::TYPE_MISMATCH));
                    break;
                }
                if (alive) {
                    rec->depRefs[i] = alive;
                    continue;
                }
                std::vector<Record*> seen;
                if (reaches(d, rec, &seen)) {
                    YR_DEBUG_ALERT("asset dependency cycle:", uint32_t(rec->type), rec->path, "->", uint32_t(id.type), id.path);
                    failRecord(rec, AssetLoadResult::CYCLE, 0);
                    abandonIfUnused(d);
                    break;
                }
                d->dependents.push_back({ rec, i });
                rec->depRecs[i] = d;
                ++rec->pendingDeps;
            }
        }

        void onStage2(Record* rec, StageResult* res) {
            std::unique_ptr<StageResult> hold(res);
            rec->ticket = 0;
            if (shutting || rec->terminated) {
                delete res->staged;
                return;
            }
            if (res->result != AssetLoadResult::OK) {
                delete res->staged;
                failRecord(rec, res->result, res->detail);
                return;
            }
            rec->staged = res->staged;
            rec->decoded = true;
            tryCreate(rec);
        }

        /// 무덤에서 work 가 끝난 것과, 다 놓여 내려간 READY 기록을 치웁니다.
        void sweep() {
            graveyard.erase(std::remove_if(graveyard.begin(), graveyard.end(),
                                           [](const std::unique_ptr<Record>& r) { return r->ticket == 0; }),
                            graveyard.end());
            for (auto it = records.begin(); it != records.end();) {
                Record* r = it->second.get();
                if (r->ready && r->weak->expired()) { it = records.erase(it); }
                else { ++it; }
            }
        }

        /// 주문의 의존 나무에서 남은 work 를 모두 모읍니다.
        static void pendingTickets(Record* rec, std::vector<Record*>* seen, std::vector<ThreadPool::Ticket>* out) {
            if (!rec || std::find(seen->begin(), seen->end(), rec) != seen->end()) { return; }
            seen->push_back(rec);
            if (rec->ticket) { out->push_back(rec->ticket); }
            for (Record* d : rec->depRecs) { pendingTickets(d, seen, out); }
        }

        bool wait(AssetOrder id) {
            for (;;) {
                auto it = orders.find(id);
                if (it == orders.end()) { return false; }
                Order* o = it->second.get();
                if (o->complete) {
                    deliverable.erase(std::remove(deliverable.begin(), deliverable.end(), id), deliverable.end());
                    deliver(id);
                    sweep();
                    return true;
                }
                // 나무의 work 중 먼저 끝나는 것부터 넘깁니다(하나에 묶여 있으면 다른 가지의 다음 단계를 못 넣음).
                std::vector<Record*> seen;
                std::vector<ThreadPool::Ticket> tickets;
                pendingTickets(o->rec, &seen, &tickets);
                if (tickets.empty() || pool.finishAny(tickets) == 0) {
                    YR_DEBUG_ALERT("asset order has no pending work:", id);
                    return false;
                }
            }
        }

        /// 그 우선도의 기한 주문 중 기한이 지났는데 안 끝난 것을 기다립니다. 그 우선도의 기한 주문이 남았으면 true.
        bool checkDeadlines(int priority) {
            std::vector<AssetOrder> due;
            bool any = false;
            const std::chrono::nanoseconds now = Updator::now();
            for (const auto& kv : orders) {
                const Order* o = kv.second.get();
                if (!o->hasDeadline || o->deadline.priority != priority) { continue; }
                any = true;
                if (o->complete) { continue; }
                const bool expired = o->deadline.kind == AssetDeadline::Kind::FRAMES ? frame - o->frameAt >= o->deadline.frames
                                                                                    : now - o->timeAt >= o->deadline.time;
                if (expired) { due.push_back(o->id); }
            }
            for (AssetOrder id : due) { wait(id); }
            for (const auto& kv : orders) {
                if (kv.second->hasDeadline && kv.second->deadline.priority == priority) { return true; }
            }
            (void)any;
            return false;
        }
    };

    // ---------------------------------------------------------------- 바깥 몸통

    AssetManagerCore::AssetManagerCore(uint32_t threads) : impl(new Impl(this, threads)) {}

    AssetManagerCore::~AssetManagerCore() {
        impl->shutting = true;
        delete impl->pumpTask;
        impl->pumpTask = nullptr;
        for (auto& kv : impl->watchers) { delete kv.second; }
        impl->watchers.clear();
        impl->pool.cancelAll();
        impl->pool.flushAll();   // 남은 완료 콜백이 결과만 버림
        for (auto& kv : impl->orders) {
            if (ReceiptState* s = kv.second->receipt) {
                s->manager = nullptr;
                s->status = STATUS_FAILED;
                s->result = AssetLoadResult::CANCELLED;
            }
        }
        impl->orders.clear();
        impl->records.clear();
        impl->graveyard.clear();
        for (auto& [t, l] : impl->loaders) { delete l; }
        for (ErasedLoader* l : impl->retiredLoaders) { delete l; }
        delete impl;
    }

    void AssetManagerCore::setLoader(AssetType type, ErasedLoader* loader) {
        if (uint32_t(type) >= ASSET_TYPE_COUNT) {
            YR_DEBUG_ALERT("unknown asset type:", uint32_t(type));
            delete loader;
            return;
        }
        for (auto& [t, l] : impl->loaders) {
            if (l->key == loader->key) {
                impl->retiredLoaders.push_back(l);
                l = loader;
                return;
            }
        }
        impl->loaders.push_back({ type, loader });
    }

    AssetOrder AssetManagerCore::request(AssetType type, const void* key, const char* path, Deliver deliver, ReceiptState* receipt,
                                         const AssetDeadline* deadline) {
        auto owned = std::make_unique<Impl::Order>();
        Impl::Order* o = owned.get();
        o->id = impl->nextOrder++;
        o->deliver = std::move(deliver);
        o->receipt = receipt;
        if (deadline) {
            o->hasDeadline = true;
            o->deadline = *deadline;
            o->frameAt = impl->frame;
            o->timeAt = Updator::now();
        }
        if (receipt) {
            receipt->manager = this;
            receipt->order = o->id;
            receipt->status = STATUS_WAITING;
        }
        impl->orders.emplace(o->id, std::move(owned));
        ErasedLoader* loader = impl->loaderOf(key);
        if (!loader) {
            impl->complete(o, nullptr, AssetLoadResult::NO_LOADER, 0);
        }
        else {
            ErasedRef* alive = nullptr;
            Impl::Record* rec = impl->findOrStart(type, loader, Impl::fold(path ? path : ""), &alive);
            if (!rec) { impl->complete(o, nullptr, AssetLoadResult::TYPE_MISMATCH, 0); }
            else if (alive) { impl->complete(o, alive, AssetLoadResult::OK, 0); }
            else {
                o->rec = rec;
                rec->orders.push_back(o);
            }
        }
        if (deadline && !impl->watchers.count(deadline->priority)) {
            impl->watchers.emplace(deadline->priority, new Impl::Watcher(impl, deadline->priority));
        }
        impl->ensurePump();
        return o->id;
    }

    bool AssetManagerCore::wait(AssetOrder order) {
        return impl->wait(order);
    }

    void AssetManagerCore::cancel(AssetOrder order) {
        auto it = impl->orders.find(order);
        if (it == impl->orders.end()) { return; }
        std::unique_ptr<Impl::Order> o = std::move(it->second);
        impl->orders.erase(it);
        if (ReceiptState* s = o->receipt) {
            s->manager = nullptr;
            s->status = STATUS_FAILED;
            s->result = AssetLoadResult::CANCELLED;
            s->detail = 0;
            delete s->ref;
            s->ref = nullptr;
        }
        if (o->complete) {
            auto& d = impl->deliverable;
            d.erase(std::remove(d.begin(), d.end(), order), d.end());
        }
        else if (Impl::Record* rec = o->rec) {
            auto& v = rec->orders;
            v.erase(std::remove(v.begin(), v.end(), o.get()), v.end());
            impl->abandonIfUnused(rec);
        }
        impl->sweep();
    }

    void AssetManagerCore::detachReceipt(ReceiptState* receipt) {
        cancel(receipt->order);
    }

    void AssetManagerCore::pump() {
        impl->pool.flush();
        std::vector<AssetOrder> ids;
        ids.swap(impl->deliverable);
        for (AssetOrder id : ids) { impl->deliver(id); }
        impl->sweep();
    }

    size_t AssetManagerCore::recordCount() const {
        return impl->records.size() + impl->graveyard.size();
    }

    size_t AssetManagerCore::orderCount() const {
        return impl->orders.size();
    }
}
