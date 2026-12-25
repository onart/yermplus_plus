#include "yr_asset_manager.h"
#include "yr_device_lost.h"
#include "yr_log.h"
#include "yr_thread_pool.h"
#include "yr_update.h"
#include "yr_update_priority.h"
#include "../platform/yr_file.h"
#include "../platform/yr_file_internal.h"

#include "yr_algorithm.h"
#include "yr_shared_ptr.h"

#include "yr_map.h"
#include "yr_unique_ptr.h"
#include "yr_function.h"

// 관리자 몸통. 상태(표·주문)는 관리자 스레드에서만 고칩니다. 작업 스레드의 work 는 붙잡은 값(로더·타입·경로·바이트)만 만지고
// 결과를 힙의 StageResult 로 넘기며, 단계 넘기기는 작업 풀의 완료 콜백(관리자 스레드, pump·wait 안)에서 합니다.
//
// 기록(Record)의 수명:
//   표(records)에 있는 것 = 불러오는 중이거나 READY(약한 기록). 실패·버림이 정해지면 표에서 빼 무덤(graveyard)으로 옮기고,
//   그 기록의 work 가 남아 있으면 완료 콜백이 결과를 버린 뒤 치웁니다. 그래서 같은 식별자를 다시 청하면 새 기록이 생깁니다.
//
// 고쳐 쓰기(reload, spec-17 T4): 일감(Job) 하나가 다시 만들 살아 있는 기록마다 그림자(Shadow)를 들고, 그림자는 표에 넣지 않은 채
// 읽기·의존 목록·디코드를 작업 스레드에서 합니다(살아 있는 기록은 그대로 공유됨). 일감 밖 의존은 보통 주문으로 받습니다. 모든 그림자가
// 끝나면(디코드·의존 받음 또는 실패) 펌프에서 한 번에: 그림자 사이 의존으로 사슬을 나누고, 사슬마다 아래에서 위로 create 하며 바로
// 맞바꿉니다(위의 것은 이미 맞바꾼 아래 것의 살아 있는 핸들을 받음). 사슬 안에서 실패하면 맞바꾼 것을 거꾸로 다시 맞바꿔 되돌립니다.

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
            Array<uint8_t> bytes;
            Array<AssetId> deps;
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
            Duration timeAt{};
            bool complete = false;           // 결과가 정해짐(아직 안 넣음)
            ErasedRef* ref = nullptr;
            AssetLoadResult result = AssetLoadResult::OK;
            uint32_t detail = 0;
            ~Order() { delete ref; }
        };

        struct Record {
            AssetType type{};
            String path;
            ErasedLoader* loader = nullptr;
            bool ready = false;              // 만들어 냄(약한 기록만 들고 있음)
            bool terminated = false;         // 실패·버림으로 무덤에 감
            ThreadPool::Ticket ticket = 0;   // 남은 work
            ErasedStaged* staged = nullptr;
            bool decoded = false;
            Array<AssetId> depIds;
            Array<Record*> depRecs;    // 아직 안 끝난 의존(끝나면 nullptr)
            Array<ErasedRef*> depRefs; // 끝난 의존의 핸들
            uint32_t pendingDeps = 0;
            Array<Pair<Record*, size_t>> dependents;   // 이 기록을 기다리는 (기록, 의존 번호)
            Array<Order*> orders;
            ErasedWeak* weak = nullptr;
            /// 만들 때 쓴 의존 식별자(고쳐 쓰기를 켰을 때만 — 쓰는 쪽을 셈).
            Array<AssetId> sources;
            /// GPU 자원을 만들었거나 그런 것을 의존으로 씀(디바이스를 되살리면 다시 만들 것, spec-62).
            bool gpu = false;
            ~Record() {
                delete staged;
                for (ErasedRef* r : depRefs) { delete r; }
                delete weak;
            }
        };

        class Pump final : public Updatee {
        public:
            explicit Pump(Impl* impl) : Updatee(Duration::zero(), PRIORITY_ASSET), impl(impl) {}
        private:
            void update(Duration) override {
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
            Watcher(Impl* impl, int priority) : Updatee(Duration::zero(), priority), impl(impl), priority(priority) {}
        private:
            void update(Duration) override {
                if (!impl->checkDeadlines(priority)) {
                    impl->watchers.erase(priority);
                    delete this;
                }
            }
            Impl* impl;
            int priority;
        };

        /// 고쳐 쓰기의 그림자 하나: 살아 있는 기록 하나를 다시 만들 것.
        struct Shadow {
            AssetId id;
            Record* live = nullptr;
            ErasedRef* liveRef = nullptr;   // 일감 동안 붙잡음
            ErasedLoader* loader = nullptr;
            ThreadPool::Ticket ticket = 0;
            ErasedStaged* staged = nullptr;
            bool decoded = false, settled = false, failed = false;
            AssetLoadResult result = AssetLoadResult::OK;
            uint32_t detail = 0;
            Array<AssetId> depIds;
            Array<int> depShadow;         // 그 의존이 이 일감의 그림자면 그 번호, 아니면 -1
            Array<ErasedRef*> depRefs;    // 일감 밖 의존의 핸들(주문으로 받음)
            uint32_t pending = 0;               // 아직 안 받은 일감 밖 의존
            ~Shadow() {
                delete staged;
                delete liveRef;
                for (ErasedRef* r : depRefs) { delete r; }
            }
        };
        struct Job {
            AssetOrder id = 0;
            Array<UniquePtr<Shadow>> shadows;
            size_t remaining = 0;   // 아직 안 끝난 그림자
            Array<AssetOrder> depOrders;   // 일감 밖 의존의 주문(reloadGpuAssets 가 그 자리에서 끝냄)
            bool finalized = false;
            Function<void(const AssetReloadReport&)> done;
        };

        /// 디바이스를 되살린 때(setDeviceLostMode(RELOAD) 동안만 있음). 앱보다 앞 순서.
        class RestoreListener final : public DeviceListener {
        public:
            explicit RestoreListener(Impl* impl) : DeviceListener(PRIORITY_ASSET), impl(impl) {}
            void onDeviceRestored() override { impl->reloadGpuAssets(); }
        private:
            Impl* impl;
        };

        AssetManagerCore* core;
        ThreadPool pool;
        Array<Pair<AssetType, ErasedLoader*>> loaders;   // 등록된 로더(T 마다 하나)
        Array<ErasedLoader*> retiredLoaders;   // 바꾼 로더(불러오는 중인 기록이 아직 가리킬 수 있음)
        Map<Pair<uint32_t, String>, UniquePtr<Record>> records;
        Array<UniquePtr<Record>> graveyard;
        Map<AssetOrder, UniquePtr<Order>> orders;
        Array<AssetOrder> deliverable;         // 결과가 정해진 주문(정해진 순서)
        AssetOrder nextOrder = 1;
        int64_t frame = 0;
        Pump* pumpTask = nullptr;
        Map<int, Watcher*> watchers;
        bool shutting = false;
        /// 고쳐 쓰기를 켬(기록이 sources 를 듦).
        bool trackDeps = false;
        Array<SharedPtrMT<Job>> jobs;
        UniquePtr<RestoreListener> restoreListener;

        Impl(AssetManagerCore* core, uint32_t threads) : core(core), pool(threads) {}

        static String fold(StringView s) {
            String r(s);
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
            if (!orders.empty() || !graveyard.empty() || !jobs.empty()) { return false; }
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
            deliverable.pushBack(o->id);
        }

        /// 주문 하나를 넣습니다(콜백을 부르거나 자리를 채움). 표에서 빼고 부릅니다(콜백 안에서 관리자를 다시 불러도 됨).
        void deliver(AssetOrder id) {
            auto it = orders.locate(id);
            if (it == orders.end()) { return; }
            UniquePtr<Order> o = std::move(it->second);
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
            auto it = records.locate(Pair<uint32_t, String>{ uint32_t(rec->type), rec->path.clone() });
            if (it != records.end() && it->second.get() == rec) {
                graveyard.pushBack(std::move(it->second));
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
                v.erase(yr::removeIf(v.begin(), v.end(), [&](const auto& e_) { return e_ == Pair<Record*, size_t>{ rec, i }; }), v.end());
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
            Array<Order*> os;
            os.swap(rec->orders);
            for (Order* o : os) { complete(o, nullptr, r, detail); }
            Array<Pair<Record*, size_t>> ds;
            ds.swap(rec->dependents);
            terminate(rec);   // 먼저 표에서 빼서, 아래 연쇄가 이 기록을 다시 만나도 멈추게
            for (auto& [d, i] : ds) {
                d->depRecs[i] = nullptr;
                failRecord(d, AssetLoadResult::DEPENDENCY, uint32_t(r));
            }
            detachFromDeps(rec);
        }

        void becomeReady(Record* rec, ErasedRef* ref) {
            if (trackDeps) { rec->sources = std::move(rec->depIds); }
            rec->ready = true;
            rec->decoded = false;
            rec->depIds.clear();
            rec->depRecs.clear();
            rec->depRefs.clear();
            delete rec->weak;
            rec->weak = ref->weak();
            Array<Order*> os;
            os.swap(rec->orders);
            for (Order* o : os) { complete(o, ref->clone(), AssetLoadResult::OK, 0); }
            Array<Pair<Record*, size_t>> ds;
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
            const uint32_t gfxCalls = gfxCallCount();
            ErasedRef* ref = rec->loader->create(rec->staged, rec->depIds, rec->depRefs, &detail);
            rec->gpu = gfxCallCount() != gfxCalls;
            for (const AssetId& id : rec->depIds) {   // 의존은 아직 붙잡고 있어 표에 있음
                auto it = records.locate(Pair<uint32_t, String>{ uint32_t(id.type), id.path.clone() });
                if (it != records.end() && it->second->gpu) { rec->gpu = true; }
            }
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
        static bool reaches(Record* from, Record* target, Array<Record*>* seen) {
            if (from == target) { return true; }
            if (yr::find(seen->begin(), seen->end(), from) != seen->end()) { return false; }
            seen->pushBack(from);
            for (Record* d : from->depRecs) {
                if (d && reaches(d, target, seen)) { return true; }
            }
            return false;
        }

        /// 1 단계(읽기 + 의존 목록, 의존이 없으면 디코드까지)를 넣습니다.
        void start(Record* rec) {
            ErasedLoader* loader = rec->loader;
            const AssetType type = rec->type;
            const DeepCopyString path(rec->path);
            rec->ticket = pool.post([loader, type, path]() -> variant8 {
                auto* res = new StageResult;
                if (loader->streamed) {
                    detail::setAssetReason(AssetReason::NONE);   // 로더가 읽기 전에 실패해도 이전 이유를 쓰지 않게
                    res->staged = loader->open(AssetId{ type, path.clone() }, &res->detail);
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
                res->bytes = readAsset(type, path.cStr());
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
        Record* findOrStart(AssetType type, ErasedLoader* loader, StringView folded, ErasedRef** alive) {
            *alive = nullptr;
            Pair<uint32_t, String> key{ uint32_t(type), String(folded) };
            auto it = records.locate(key);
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
            auto owned = makeUnique<Record>();
            Record* rec = owned.get();
            rec->type = type;
            rec->path = folded;
            rec->loader = loader;
            records.tryEmplace(std::move(key), std::move(owned));
            start(rec);
            return rec;
        }

        void onStage1(Record* rec, StageResult* res) {
            UniquePtr<StageResult> hold(res);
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
            auto* bytes = new Array<uint8_t>(std::move(res->bytes));
            rec->ticket = pool.post([loader, bytes]() -> variant8 {
                auto* r = new StageResult;
                UniquePtr<Array<uint8_t>> b(bytes);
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
                Array<Record*> seen;
                if (reaches(d, rec, &seen)) {
                    YR_DEBUG_ALERT("asset dependency cycle:", uint32_t(rec->type), rec->path, "->", uint32_t(id.type), id.path);
                    failRecord(rec, AssetLoadResult::CYCLE, 0);
                    abandonIfUnused(d);
                    break;
                }
                d->dependents.pushBack({ rec, i });
                rec->depRecs[i] = d;
                ++rec->pendingDeps;
            }
        }

        void onStage2(Record* rec, StageResult* res) {
            UniquePtr<StageResult> hold(res);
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
            graveyard.erase(yr::removeIf(graveyard.begin(), graveyard.end(),
                                           [](const UniquePtr<Record>& r) { return r->ticket == 0; }),
                            graveyard.end());
            for (auto it = records.begin(); it != records.end();) {
                Record* r = it->second.get();
                if (r->ready && r->weak->expired()) { it = records.erase(it); }
                else { ++it; }
            }
        }

        /// 주문의 의존 나무에서 남은 work 를 모두 모읍니다.
        static void pendingTickets(Record* rec, Array<Record*>* seen, Array<ThreadPool::Ticket>* out) {
            if (!rec || yr::find(seen->begin(), seen->end(), rec) != seen->end()) { return; }
            seen->pushBack(rec);
            if (rec->ticket) { out->pushBack(rec->ticket); }
            for (Record* d : rec->depRecs) { pendingTickets(d, seen, out); }
        }

        bool wait(AssetOrder id) {
            for (;;) {
                auto it = orders.locate(id);
                if (it == orders.end()) { return false; }
                Order* o = it->second.get();
                if (o->complete) {
                    deliverable.erase(yr::removeIf(deliverable.begin(), deliverable.end(), [&](const auto& e_) { return e_ == id; }), deliverable.end());
                    deliver(id);
                    sweep();
                    return true;
                }
                // 나무의 work 중 먼저 끝나는 것부터 넘깁니다(하나에 묶여 있으면 다른 가지의 다음 단계를 못 넣음).
                Array<Record*> seen;
                Array<ThreadPool::Ticket> tickets;
                pendingTickets(o->rec, &seen, &tickets);
                if (tickets.empty() || pool.finishAny(tickets) == 0) {
                    YR_DEBUG_ALERT("asset order has no pending work:", id);
                    return false;
                }
            }
        }

        // ------------------------------------------------------------ 고쳐 쓰기(reload)

        void settle(Job& job, Shadow* s) {
            if (s->settled || s->failed || !s->decoded || s->pending != 0 || s->ticket != 0) { return; }
            s->settled = true;
            --job.remaining;
        }

        void settleFail(Job& job, Shadow* s, AssetLoadResult r, uint32_t detail) {
            if (s->failed) { return; }
            s->failed = true;
            s->result = r;
            s->detail = detail;
            if (!s->settled) {
                s->settled = true;
                --job.remaining;
            }
        }

        /// 그림자의 첫 work(읽기 + 의존 목록, 의존이 없으면 디코드까지)를 넣습니다.
        void startShadow(const SharedPtrMT<Job>& job, Shadow* s) {
            ErasedLoader* loader = s->loader;
            const AssetType type = s->id.type;
            const DeepCopyString path(s->id.path);
            s->ticket = pool.post([loader, type, path]() -> variant8 {
                auto* res = new StageResult;
                res->bytes = readAsset(type, path.cStr());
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
            }, [this, job, s](variant8 v) { onShadow1(job, s, static_cast<StageResult*>(v.vp)); });
        }

        void onShadow1(const SharedPtrMT<Job>& job, Shadow* s, StageResult* res) {
            UniquePtr<StageResult> hold(res);
            s->ticket = 0;
            if (shutting || job->finalized || s->failed) {
                delete res->staged;
                return;
            }
            if (res->result != AssetLoadResult::OK) {
                delete res->staged;
                settleFail(*job, s, res->result, res->detail);
                return;
            }
            if (!s->loader->hasDependencies) {
                s->staged = res->staged;
                s->decoded = true;
                settle(*job, s);
                return;
            }
            ErasedLoader* loader = s->loader;
            auto* bytes = new Array<uint8_t>(std::move(res->bytes));
            s->ticket = pool.post([loader, bytes]() -> variant8 {
                auto* r = new StageResult;
                UniquePtr<Array<uint8_t>> b(bytes);
                r->staged = loader->decode(std::move(*b), &r->detail);
                if (!r->staged) { r->result = AssetLoadResult::DECODE; }
                return variant8(static_cast<void*>(r));
            }, [this, job, s](variant8 v) {
                UniquePtr<StageResult> r(static_cast<StageResult*>(v.vp));
                s->ticket = 0;
                if (shutting || job->finalized || s->failed) {
                    delete r->staged;
                    return;
                }
                if (r->result != AssetLoadResult::OK) {
                    delete r->staged;
                    settleFail(*job, s, r->result, r->detail);
                    return;
                }
                s->staged = r->staged;
                s->decoded = true;
                settle(*job, s);
            });
            // 의존: 이 일감의 그림자면 그것을(맞바꾼 뒤의 살아 있는 핸들), 아니면 보통 주문으로 받음
            const size_t n = res->deps.size();
            s->depIds = std::move(res->deps);
            s->depShadow.assign(n, -1);
            s->depRefs.assign(n, nullptr);
            for (size_t i = 0; i < n && !s->failed; ++i) {
                AssetId& id = s->depIds[i];
                id.path = fold(id.path);
                if (uint32_t(id.type) >= ASSET_TYPE_COUNT) {
                    settleFail(*job, s, AssetLoadResult::DECODE, 0);
                    break;
                }
                for (size_t k = 0; k < job->shadows.size(); ++k) {
                    if (job->shadows[k]->id.type == id.type && job->shadows[k]->id.path == id.path) { s->depShadow[i] = int(k); }
                }
                if (s->depShadow[i] >= 0) { continue; }
                ErasedLoader* depLoader = onlyLoaderOf(id.type);
                if (!depLoader) {
                    settleFail(*job, s, AssetLoadResult::DEPENDENCY, uint32_t(AssetLoadResult::NO_LOADER));
                    break;
                }
                ++s->pending;
                const AssetOrder order = core->request(id.type, depLoader->key, id.path.cStr(), [this, job, s, i](ErasedRef* ref, AssetLoadResult r, uint32_t detail) {
                    (void)detail;
                    --s->pending;
                    if (job->finalized || s->failed) { return; }
                    if (r != AssetLoadResult::OK || !ref) {
                        settleFail(*job, s, AssetLoadResult::DEPENDENCY, uint32_t(r));
                        return;
                    }
                    s->depRefs[i] = ref->clone();
                    settle(*job, s);
                }, nullptr, nullptr);
                job->depOrders.pushBack(order);
            }
        }

        /// 그림자가 다 끝난 일감: 사슬마다 아래에서 위로 create·맞바꿈, 실패한 사슬은 되돌림. 펌프에서 부릅니다.
        void finalize(const SharedPtrMT<Job>& job) {
            job->finalized = true;
            const Job* done = job.get();
            for (size_t i = jobs.size(); i-- > 0;) {
                if (jobs[i].get() == done) { jobs.erase(jobs.begin() + ptrdiff_t(i)); }
            }
            AssetReloadReport report;
            const size_t n = job->shadows.size();
            // 사슬: 그림자 사이 의존으로 묶음
            Array<size_t> root(n);
            for (size_t i = 0; i < n; ++i) { root[i] = i; }
            auto find = [&](size_t i) {
                while (root[i] != i) { i = root[i] = root[root[i]]; }
                return i;
            };
            for (size_t i = 0; i < n; ++i) {
                for (int k : job->shadows[i]->depShadow) {
                    if (k >= 0) { root[find(i)] = find(size_t(k)); }
                }
            }
            Array<uint8_t> chainFailed(n, 0);
            for (size_t i = 0; i < n; ++i) {
                if (job->shadows[i]->failed) { chainFailed[find(i)] = 1; }
            }
            for (size_t c = 0; c < n; ++c) {
                if (find(c) != c || chainFailed[c]) { continue; }
                // 아래에서 위로(의존 그림자를 먼저)
                Array<Shadow*> order;
                Array<uint8_t> placed(n, 0);
                for (bool grew = true; grew;) {
                    grew = false;
                    for (size_t i = 0; i < n; ++i) {
                        if (placed[i] || find(i) != c) { continue; }
                        bool ready = true;
                        for (int k : job->shadows[i]->depShadow) { ready = ready && (k < 0 || placed[size_t(k)]); }
                        if (!ready) { continue; }
                        placed[i] = 1;
                        order.pushBack(job->shadows[i].get());
                        grew = true;
                    }
                }
                Shadow* bad = nullptr;
                AssetLoadResult badResult = AssetLoadResult::OK;
                uint32_t badDetail = 0;
                for (size_t i = 0; i < n && !bad; ++i) {
                    if (find(i) == c && !placed[i]) {
                        bad = job->shadows[i].get();
                        badResult = AssetLoadResult::CYCLE;
                    }
                }
                Array<Pair<Shadow*, ErasedRef*>> swapped;
                for (Shadow* s : order) {
                    if (bad) { break; }
                    Array<ErasedRef*> refs(s->depIds.size(), nullptr);
                    for (size_t i = 0; i < refs.size(); ++i) {
                        refs[i] = s->depShadow[i] >= 0 ? job->shadows[size_t(s->depShadow[i])]->liveRef : s->depRefs[i];
                    }
                    uint32_t detail = 0;
                    const uint32_t gfxCalls = gfxCallCount();
                    ErasedRef* fresh = s->loader->create(s->staged, s->depIds, refs, &detail);
                    if (fresh) {
                        s->live->gpu = gfxCallCount() != gfxCalls;
                        for (const AssetId& id : s->depIds) {
                            auto it = records.locate(Pair<uint32_t, String>{ uint32_t(id.type), id.path.clone() });
                            if (it != records.end() && it->second->gpu) { s->live->gpu = true; }
                        }
                    }
                    delete s->staged;
                    s->staged = nullptr;
                    if (!fresh) {
                        bad = s;
                        badResult = AssetLoadResult::DECODE;
                        badDetail = detail;
                        break;
                    }
                    if (!s->loader->replace(s->liveRef, fresh)) {
                        delete fresh;
                        bad = s;
                        badResult = AssetLoadResult::NOT_RELOADABLE;
                        break;
                    }
                    swapped.pushBack({ s, fresh });
                }
                if (bad) {
                    // 그 자리에서 되돌림(위의 것부터 다시 맞바꿈)
                    for (size_t k = swapped.size(); k-- > 0;) {
                        swapped[k].first->loader->replace(swapped[k].first->liveRef, swapped[k].second);
                        delete swapped[k].second;
                    }
                    report.failed.pushBack({ AssetId{ bad->id.type, bad->id.path.clone() }, badResult, badDetail });
                    continue;
                }
                for (auto& [s, old] : swapped) {
                    if (trackDeps) { s->live->sources = std::move(s->depIds); }
                    report.swapped.pushBack(AssetId{ s->id.type, s->id.path.clone() });
                    delete old;   // 옛 내용(GPU 는 지연 해제)
                }
            }
            for (size_t i = 0; i < n; ++i) {
                const Shadow* s = job->shadows[i].get();
                if (s->failed) { report.failed.pushBack({ AssetId{ s->id.type, s->id.path.clone() }, s->result, s->detail }); }
            }
            if (job->done) { job->done(report); }
        }

        /// 디바이스를 되살렸음(onDeviceRestored): GPU 자원을 든 살아 있는 것을 모두 다시 읽어 맞바꿈. 다 될 때까지 기다립니다.
        void reloadGpuAssets() {
            Array<AssetId> ids;
            for (const auto& kv : records) {
                const Record* rec = kv.second.get();
                if (rec->ready && rec->gpu && !rec->weak->expired()) { ids.pushBack(AssetId{ rec->type, rec->path.clone() }); }
            }
            if (ids.empty()) { return; }
            core->reload(ids, [](const AssetReloadReport& report) {
                LOGWITH("Assets reloaded for the new graphics device:", report.swapped.size(), "failed", report.failed.size());
                for (const AssetReloadReport::Failure& f : report.failed) {
                    LOGERROR("Asset not reloaded: type", uint32_t(f.id.type), f.id.path, "result", uint32_t(f.result), "detail", f.detail);
                }
            });
            const SharedPtrMT<Job> job = jobs.back();
            for (;;) {
                while (!job->depOrders.empty()) {   // 일감 밖 의존(다른 주문의 콜백은 부르지 않음)
                    const AssetOrder id = job->depOrders.back();
                    job->depOrders.popBack();
                    wait(id);
                }
                if (job->remaining == 0) { break; }
                Array<ThreadPool::Ticket> tickets;
                for (const UniquePtr<Shadow>& s : job->shadows) {
                    if (s->ticket) { tickets.pushBack(s->ticket); }
                }
                if (tickets.empty() || pool.finishAny(tickets) == 0) {
                    YR_DEBUG_ALERT("asset reload has no pending work:", job->id);
                    return;   // 남은 것은 펌프가 넣음
                }
            }
            finalize(job);
            sweep();
        }

        /// 그 우선도의 기한 주문 중 기한이 지났는데 안 끝난 것을 기다립니다. 그 우선도의 기한 주문이 남았으면 true.
        bool checkDeadlines(int priority) {
            Array<AssetOrder> due;
            bool any = false;
            const Duration now = Updator::now();
            for (const auto& kv : orders) {
                const Order* o = kv.second.get();
                if (!o->hasDeadline || o->deadline.priority != priority) { continue; }
                any = true;
                if (o->complete) { continue; }
                const bool expired = o->deadline.kind == AssetDeadline::Kind::FRAMES ? frame - o->frameAt >= o->deadline.frames
                                                                                    : now - o->timeAt >= o->deadline.time;
                if (expired) { due.pushBack(o->id); }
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
        impl->restoreListener.reset();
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
        impl->jobs.clear();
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
                impl->retiredLoaders.pushBack(l);
                l = loader;
                return;
            }
        }
        impl->loaders.pushBack({ type, loader });
    }

    AssetOrder AssetManagerCore::request(AssetType type, const void* key, const char* path, Deliver deliver, ReceiptState* receipt,
                                         const AssetDeadline* deadline) {
        auto owned = makeUnique<Impl::Order>();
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
        impl->orders.tryEmplace(o->id, std::move(owned));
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
                rec->orders.pushBack(o);
            }
        }
        if (deadline && !impl->watchers.contains(deadline->priority)) {
            impl->watchers.tryEmplace(deadline->priority, new Impl::Watcher(impl, deadline->priority));
        }
        impl->ensurePump();
        return o->id;
    }

    bool AssetManagerCore::wait(AssetOrder order) {
        return impl->wait(order);
    }

    void AssetManagerCore::cancel(AssetOrder order) {
        auto it = impl->orders.locate(order);
        if (it == impl->orders.end()) { return; }
        UniquePtr<Impl::Order> o = std::move(it->second);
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
            d.erase(yr::removeIf(d.begin(), d.end(), [&](const auto& e_) { return e_ == order; }), d.end());
        }
        else if (Impl::Record* rec = o->rec) {
            auto& v = rec->orders;
            v.erase(yr::removeIf(v.begin(), v.end(), [&](const auto& e_) { return e_ == o.get(); }), v.end());
            impl->abandonIfUnused(rec);
        }
        impl->sweep();
    }

    void AssetManagerCore::detachReceipt(ReceiptState* receipt) {
        cancel(receipt->order);
    }

    void AssetManagerCore::pump() {
        impl->pool.flush();
        Array<AssetOrder> ids;
        ids.swap(impl->deliverable);
        for (AssetOrder id : ids) { impl->deliver(id); }
        // 그림자가 다 끝난 고쳐 쓰기를 이 자리(프레임 맨 앞)에서 한꺼번에
        Array<SharedPtrMT<Impl::Job>> ready;
        for (const SharedPtrMT<Impl::Job>& j : impl->jobs) {
            if (j->remaining == 0) { ready.pushBack(j); }
        }
        for (const SharedPtrMT<Impl::Job>& j : ready) { impl->finalize(j); }
        impl->sweep();
    }

    void AssetManagerCore::enableReload() { impl->trackDeps = true; }

    void AssetManagerCore::setDeviceLostMode(AssetDeviceLostMode mode) {
        if (mode == AssetDeviceLostMode::NONE) { impl->restoreListener.reset(); }
        else if (mode == AssetDeviceLostMode::RELOAD) {
            if (!impl->restoreListener) { impl->restoreListener = makeUnique<Impl::RestoreListener>(impl); }
        }
        else { YR_DEBUG_ALERT("unknown AssetDeviceLostMode:", uint32_t(mode)); }
    }

    AssetOrder AssetManagerCore::reload(const Array<AssetId>& ids, Function<void(const AssetReloadReport&)> done) {
        auto job = makeSharedMT<Impl::Job>();
        job->id = impl->nextOrder++;
        job->done = std::move(done);
        // 살아 있는 것을 그림자로(같은 것은 한 번)
        auto addLive = [&](Impl::Record* rec) {
            for (const UniquePtr<Impl::Shadow>& s : job->shadows) {
                if (s->live == rec) { return false; }
            }
            if (!rec->ready || !rec->weak) { return false; }
            ErasedRef* ref = rec->weak->lock();
            if (!ref) { return false; }
            auto s = makeUnique<Impl::Shadow>();
            s->id = AssetId{ rec->type, rec->path.clone() };
            s->live = rec;
            s->liveRef = ref;
            s->loader = rec->loader;
            job->shadows.pushBack(std::move(s));
            return true;
        };
        for (const AssetId& id : ids) {
            if (uint32_t(id.type) >= ASSET_TYPE_COUNT) { continue; }
            auto it = impl->records.locate(Pair<uint32_t, String>{ uint32_t(id.type), Impl::fold(id.path) });
            if (it != impl->records.end()) { addLive(it->second.get()); }
        }
        // 쓰는 쪽(거꾸로 간선 — 켰을 때만): 더 붙지 않을 때까지. 바뀐 것 자체가 살아 있지 않아도(쓰는 쪽이 내용만 옮겨 들고 핸들은
        // 놓은 텍스처 등) 그것을 의존으로 만든 살아 있는 것은 다시 만듭니다(그 의존은 보통 주문으로 새로 읽힘).
        if (impl->trackDeps) {
            Array<AssetId> changed;
            for (const AssetId& id : ids) {
                if (uint32_t(id.type) < ASSET_TYPE_COUNT) { changed.pushBack(AssetId{ id.type, Impl::fold(id.path) }); }
            }
            for (bool grew = true; grew;) {
                grew = false;
                for (auto& kv : impl->records) {
                    Impl::Record* rec = kv.second.get();
                    if (!rec->ready) { continue; }
                    bool uses = false;
                    for (const AssetId& src : rec->sources) {
                        for (const AssetId& c : changed) { uses = uses || (c.type == src.type && c.path == src.path); }
                        for (const UniquePtr<Impl::Shadow>& s : job->shadows) { uses = uses || (s->id.type == src.type && s->id.path == src.path); }
                    }
                    if (uses && addLive(rec)) { grew = true; }
                }
            }
        }
        job->remaining = job->shadows.size();
        impl->jobs.pushBack(job);
        for (const UniquePtr<Impl::Shadow>& s : job->shadows) {
            if (!s->loader->reloadable) { impl->settleFail(*job, s.get(), AssetLoadResult::NOT_RELOADABLE, 0); }
            else { impl->startShadow(job, s.get()); }
        }
        impl->ensurePump();
        return job->id;
    }

    bool AssetManagerCore::reattachPack(const char* path, Array<PackChange>* changed) {
        // 읽는 중인 work 가 없게(완료 콜백이 다음 work 를 넣으면 그것까지)
        do { impl->pool.flushAll(); } while (impl->pool.busy());
        return reattachAssetPack(path, changed);
    }

    size_t AssetManagerCore::recordCount() const {
        return impl->records.size() + impl->graveyard.size();
    }

    size_t AssetManagerCore::orderCount() const {
        return impl->orders.size();
    }
}
