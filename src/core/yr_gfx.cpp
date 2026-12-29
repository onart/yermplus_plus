#include "yr_gfx.h"
#include "yr_device_lost.h"
#include "yr_app.h"
#include "yr_gfx_pass.h"
#include "yr_gpu_capture.h"
#include "yr_update.h"
#include "../platform/yr_gui_internal.h"
#include "yr_update_priority.h"
#include "yr_log.h"

#include "yr_algorithm.h"
#include "yr_unique_ptr.h"

#include <atomic>
#include <cstring>
#include <mutex>

namespace yr {

#if YR_GPU_DEBUG_NAMES
    void detail::DebugName::set(StringView name) noexcept {
        size_t n = name.size();
        if(n > sizeof(text) - 1) {
            n = sizeof(text) - 1;
            while(n > 0 && (static_cast<unsigned char>(name[n]) & 0xC0) == 0x80) --n;   // UTF-8 이어지는 바이트 앞에서 자르지 않음
        }
        if(n) std::memcpy(text, name.data(), n);
        text[n] = 0;
    }
#endif
    namespace {
        std::atomic<uint32_t> gfxValidationErrors{ 0 };
    }

    uint32_t gfxValidationErrorCount() noexcept { return gfxValidationErrors.load(std::memory_order_relaxed); }

    void detail::countGfxValidationError() noexcept { gfxValidationErrors.fetch_add(1, std::memory_order_relaxed); }


    // =====================================================================
    // vsync (창별 설정 - 값은 창 상태 안의 WindowGfx 에)
    // =====================================================================

    void setVSync(const Window& window, bool on){
        if(auto g = detail::windowGfx(window)) g->vsync = on;
    }

    // =====================================================================
    // GfxGraph
    // =====================================================================

    GfxGraph::GfxGraph(){
        createBackend();
    }

    // ExecGraph 의 소멸자는 이 부분이 파괴된 뒤에 돌므로, gfx 연결의 동기화는 여기서 먼저 정리합니다.
    // 실행 순서 연결은 이어서 ExecGraph 의 소멸자가 끊습니다.
    GfxGraph::~GfxGraph(){
        for(auto& [key, e] : gfxPreds){
            unlinkSync(*e.pred, *this, e.sync);
            e.pred->eraseGfxSuccessor(this, e.sync);
        }
        gfxPreds.clear();

        // 후속 연결마다 그 후속의 gfxPreds 에서 해당 key 를 찾아 지웁니다. 동기화 객체가 없는 백엔드는 sync 가 모두 nullptr 이라
        // 선행 포인터까지 대조합니다(sync 만 보면 다른 선행의 연결을 지움).
        while(!gfxSuccs.empty()){
            const GfxOut o = gfxSuccs.back();
            gfxSuccs.popBack();
            unlinkSync(*this, *o.succ, o.sync);
            for(auto it = o.succ->gfxPreds.begin(); it != o.succ->gfxPreds.end(); ++it){
                if(it->second.pred == this && it->second.sync == o.sync){ o.succ->gfxPreds.erase(it); break; }
            }
        }

        destroyBackend();
    }

    void GfxGraph::eraseGfxSuccessor(GfxGraph* succ, void* sync){
        for(auto it = gfxSuccs.begin(); it != gfxSuccs.end(); ++it){
            if(it->succ == succ && it->sync == sync){
                *it = gfxSuccs.back();
                gfxSuccs.popBack();
                return;
            }
        }
    }

    void GfxGraph::dropGfxKey(int key){
        auto it = gfxPreds.locate(key);
        if(it == gfxPreds.end()) return;
        unlinkSync(*it->second.pred, *this, it->second.sync);
        it->second.pred->eraseGfxSuccessor(this, it->second.sync);
        gfxPreds.erase(it);
    }

    void GfxGraph::setPredecessor(int key, GfxGraph* pred){
        YR_GFX_TICK_ONLY();
        if(!pred){ setPredecessor(key, nullptr); return; }
        auto it = gfxPreds.locate(key);
        if(it != gfxPreds.end() && it->second.pred == pred) return;   // 그대로
        dropGfxKey(key);
        ExecGraph::setPredecessor(key, static_cast<ExecGraph*>(pred));
        void* sync = linkSync(*pred, *this);
        gfxPreds.tryEmplace(key, GfxEdge{ pred, sync });
        pred->gfxSuccs.pushBack(GfxOut{ this, sync });
    }

    void GfxGraph::setPredecessor(int key, ExecGraph* pred){
        YR_GFX_TICK_ONLY();
        dropGfxKey(key);
        ExecGraph::setPredecessor(key, pred);
    }

    void GfxGraph::setPredecessor(int key, std::nullptr_t){
        YR_GFX_TICK_ONLY();
        dropGfxKey(key);
        ExecGraph::setPredecessor(key, nullptr);
    }

    // =====================================================================
    // 프레임 트리거
    // =====================================================================

    namespace {
        /// 등록된 싱크를 매 프레임 run(Context::frameSN) 으로 당기는 Updatee.
        /// 첫 싱크가 등록될 때 생기고 마지막 싱크가 빠질 때 사라집니다. 그래서 싱크(창)를
        /// 전부 정리하면 Updator::finalize 전에 알아서 내려갑니다.
        class FrameTrigger final : public Updatee {
        public:
            static void add(PresentGraph* sink){
                if(!inst) inst = new FrameTrigger;
                inst->sinks.pushBack(sink);
            }
            static void remove(PresentGraph* sink){
                if(!inst) return;
                auto& v = inst->sinks;
                auto it = yr::find(v.begin(), v.end(), sink);
                if(it == v.end()) return;
                if(inst->running){ *it = nullptr; return; }   // 순회 중이면 칸만 비우고 끝에서 정리
                v.erase(it);
                if(v.empty()){ delete inst; inst = nullptr; }
            }

        private:
            FrameTrigger() : Updatee(Duration::zero(), PRIORITY_RENDER) {}

            void update(Duration) override {
                running = true;
                // 등록 순서대로. 도중에 붙은 싱크는 다음 프레임부터(크기를 먼저 잡음).
                // 하나도 표시하지 않았으면 Updator 에 알려 프레임 끝에 쉬게 합니다(최소화 등으로
                // vsync 대기가 없어져 tick 이 최대 속도로 도는 것을 막음).
                const size_t n = sinks.size();
                bool presented = false;
                for(size_t i = 0; i < n; ++i){
                    if(!sinks[i]) continue;
                    sinks[i]->run(static_cast<uint64_t>(Context::frameSN));   // 0 이 아님: 싱크들이 공유한 노드도 프레임에 한 번
                    if(sinks[i]){       // run 도중 자기가 빠졌을 수 있음
                        const SurfaceStatus st = sinks[i]->surfaceStatus();
                        presented |= st == SurfaceStatus::READY || st == SurfaceStatus::SUBOPTIMAL;
                    }
                }
                detail::flushGraphicsFrame();   // 싱크가 조인하지 않은 병렬 노드(표시하지 못한 프레임 등)를 냄
                if(presented) detail::notifyPresented();   // 대기 꼴의 홀드 중 쉼 판단(spec-49 EL)
                else Updator::notifyNoPresent();
                running = false;
                sinks.erase(yr::removeIf(sinks.begin(), sinks.end(), [&](const auto& e_) { return e_ == nullptr; }), sinks.end());
                if(sinks.empty()){ inst = nullptr; delete this; }   // 자기 update 안의 파괴는 안전(설계 01)
            }

            inline static FrameTrigger* inst = nullptr;
            Array<PresentGraph*> sinks;
            bool running = false;
        };
    }

    // =====================================================================
    // 읽기 표·펌프 (spec-04n G8)
    // =====================================================================
    //
    // 표 번호는 1 부터 단조 증가합니다. 콜백을 부르기 전인 표만 waiting 에 두고, isReadbackDone 은 "낸 적 있고 기다리는 중이 아님"입니다.
    // 펌프는 기다리는 표가 있을 때만 살아 있는 프레임 작업(PRIORITY_READBACK)이고, 매 프레임 미뤄 둔 실패와 백엔드의 펜스를 봅니다.
    // 그래서 화면 노드가 없어도(헤드리스 시험 틀) 돕니다.

    namespace {
        struct FailedReadback {
            uint64_t id;
            ReadbackCallback callback;
            void* user;
            GfxResult result;
        };

        uint64_t lastTicket = 0;
        Array<uint64_t> waitingTickets;
        Array<FailedReadback> failedReadbacks;

        class ReadbackPump final : public Updatee {
        public:
            static void ensure(){
                if(!inst) inst = new ReadbackPump;
            }

        private:
            ReadbackPump() : Updatee(Duration::zero(), PRIORITY_READBACK) {}

            void update(Duration) override {
                detail::flushReadbackFailures();
                detail::pollReadbacks();
                if(waitingTickets.empty()){ inst = nullptr; delete this; }   // 자기 update 안의 파괴는 안전(설계 01)
            }

            inline static ReadbackPump* inst = nullptr;
            FrameHold hold;   // 기다리는 표가 있는 동안 대기 꼴 루프도 계속 돌며 펜스·mapAsync 를 봄(spec-49 EL)
        };
    }

    uint64_t detail::issueReadbackTicket(){
        const uint64_t id = ++lastTicket;
        waitingTickets.pushBack(id);
        ReadbackPump::ensure();
        return id;
    }

    void detail::retireReadbackTicket(uint64_t id){
        auto it = yr::find(waitingTickets.begin(), waitingTickets.end(), id);
        if(it == waitingTickets.end()){ YR_DEBUG_ALERT("retiring an unknown readback ticket:", id); return; }
        *it = waitingTickets.back();
        waitingTickets.popBack();
    }

    ReadbackTicket detail::failReadback(ReadbackCallback callback, void* user, GfxResult result){
        if(!callback) return {};
        const uint64_t id = issueReadbackTicket();
        failedReadbacks.pushBack({ id, callback, user, result });
        return { id };
    }

    void detail::flushReadbackFailures(){
        // 콜백 안에서 새 실패가 쌓일 수 있어 바꿔 들고 돕니다(새 것은 다음 펌프).
        Array<FailedReadback> v;
        v.swap(failedReadbacks);
        for(const FailedReadback& f : v){
            ReadbackResult r;
            r.result = f.result;
            retireReadbackTicket(f.id);
            f.callback(r, f.user);
        }
    }

    bool Graphics::isReadbackDone(ReadbackTicket ticket){
        if(ticket.id == 0) return true;
        if(ticket.id > lastTicket){ YR_DEBUG_ALERT("unknown readback ticket:", ticket.id); return true; }
        return yr::find(waitingTickets.begin(), waitingTickets.end(), ticket.id) == waitingTickets.end();
    }

    // =====================================================================
    // 디바이스 잃음 (spec-62)
    // =====================================================================

    namespace {
        std::atomic<bool> gDeviceLost{ false };   // 알았고 아직 회수하지 않음
        std::mutex gStaleMutex;                   // GfxObject::staleLogged(병렬 기록 스레드도 묶음)

        DeviceLostPolicy gLostPolicy = DeviceLostPolicy::NOTIFY;
        TimePoint gRestoredAt{};         // 마지막으로 되살린 때
        TimePoint gWaitingSince{};       // 디바이스가 준비되기를 기다리기 시작한 때(DeviceRecreate::PENDING). 안 기다리면 0
        bool gWaitLogged = false;        // 오래 기다린다고 이미 남김
        uint32_t gQuickLosses = 0;       // 되살린 지 얼마 안 되어 다시 잃은 횟수(이어진 것)
        uint32_t gRefills = 0;           // refillLost 가 채운 횟수
        bool gRestoring = false;         // restoreDevice 안(세트는 끝에 한 번에 되살림)
        constexpr uint32_t MAX_QUICK_LOSSES = 3;
        constexpr Duration QUICK_LOSS = Duration::s(10);
        constexpr Duration SLOW_RESTORE = Duration::s(5);
    }

    void Graphics::setDeviceLostPolicy(DeviceLostPolicy policy) {
        YR_GFX_TICK_ONLY();
        gLostPolicy = policy;
    }

    void detail::reportDeviceLost(const char* where, int64_t code) noexcept {
        if(gDeviceLost.exchange(true)) return;
        LOGERROR("Graphics device lost:", where, code);
        wakeNextTick(WakeReason::ENGINE);   // 대기 꼴(spec-49 EL)이 자지 않고 다음 tick 에서 회수하게
        signalWindowEvents();
    }

    bool detail::deviceLostPending() noexcept { return gDeviceLost.load(); }
    void detail::clearDeviceLost() noexcept { gDeviceLost.store(false); }

    void detail::processDeviceLost() {
        if(!gDeviceLost.load()) {
            if(gWaitingSince != TimePoint{}) restoreDevice();
            return;
        }
        gWaitingSince = TimePoint{};
        reclaimGraphicsDevice();
        gpuCaptureDeviceLost();   // 열린 프레임 캡처를 버림(회수가 병렬 기록을 다 거둔 뒤 — spec-65 FC)
        gDeviceLost.store(false);
        pollReadbacks();   // 기다리던 읽기는 여기서 DEVICE_LOST 로 한 번씩
        flushReadbackFailures();
        notifyDeviceLost();
        if(gLostPolicy != DeviceLostPolicy::RECREATE) return;
        // 되살리자마자 다시 잃는 GPU 에 매 tick 새로 만들지 않게
        if(gRestoredAt != TimePoint{} && TimePoint::now() - gRestoredAt < QUICK_LOSS) ++gQuickLosses;
        else gQuickLosses = 0;
        if(gQuickLosses >= MAX_QUICK_LOSSES) {
            LOGERROR("Graphics device keeps getting lost; not recreating it again:", backendName());
            return;
        }
        restoreDevice();
    }

    detail::DeviceRecreate detail::restoreDevice() {
        YR_GFX_TICK_ONLY(DeviceRecreate::FAILED);
        const bool ready = Graphics::isDeviceReady();
        const DeviceRecreate made = gDeviceLost.load() || ready ? DeviceRecreate::FAILED : recreateGraphicsDevice();
        if(made == DeviceRecreate::PENDING) {
            if(gWaitingSince == TimePoint{}) {
                gWaitingSince = TimePoint::now();
                gWaitLogged = false;
            }
            else if(!gWaitLogged && TimePoint::now() - gWaitingSince > SLOW_RESTORE) {
                gWaitLogged = true;
                LOGWARN("Waiting for the graphics device to come back for more than 5 seconds:", backendName());   // 알리기만 하고 계속 기다림
            }
            return made;
        }
        gWaitingSince = TimePoint{};
        if(made == DeviceRecreate::FAILED) {
            if(!gDeviceLost.load() && !ready) LOGERROR("Failed to recreate the graphics device:", backendName());
            return made;
        }
        LOGWITH("Graphics device recreated:", backendName());
        gRestoredAt = TimePoint::now();
        gRestoring = true;
        reviveGraphicsObjects();
        reviveResourceSets();     // 받는 쪽이 바로 그려도 되게
        notifyDeviceRestored();   // 주인이 텍스처·메시를 다시 채움
        gRestoring = false;
        reviveResourceSets();     // 그것을 든 세트
        return DeviceRecreate::DONE;
    }

    bool detail::keepsForRestore() noexcept { return gLostPolicy == DeviceLostPolicy::RECREATE; }

    bool detail::refillLost(GfxObject* lost, GfxObject* fresh) {
        if(!moveIntoLost(lost, fresh)) return false;
        ++gRefills;
        if(!gRestoring) reviveResourceSets();
        return true;
    }

    uint32_t detail::lostRefillCount() noexcept { return gRefills; }

    bool Texture::recreate(const TextureCreationOptions& opts) {
        YR_GFX_TICK_ONLY(false);
        if(!detail::isLostObject(get())) return false;
        const Texture fresh = Graphics::createTexture(opts);
        return fresh && detail::refillLost(get(), fresh.get());
    }

    bool Mesh::recreate(const MeshCreationOptions& opts) {
        YR_GFX_TICK_ONLY(false);
        if(!detail::isLostObject(get())) return false;
        const Mesh fresh = Graphics::createMesh(opts);
        return fresh && detail::refillLost(get(), fresh.get());
    }

    bool StorageBuffer::recreate(const StorageBufferCreationOptions& opts) {
        YR_GFX_TICK_ONLY(false);
        if(!detail::isLostObject(get())) return false;
        const StorageBuffer fresh = Graphics::createStorageBuffer(opts);
        return fresh && detail::refillLost(get(), fresh.get());
    }

    void detail::logStaleHandle(const GfxObject* o, const char* kind) noexcept {
        if(!o) return;
        std::lock_guard<std::mutex> lock(gStaleMutex);
        if(o->staleLogged) return;
        o->staleLogged = true;
        LOGERROR(kind, "handle belongs to a lost graphics device; draws and updates using it are skipped until it is created again:", static_cast<const void*>(o));
    }

    // =====================================================================
    // PresentGraph
    // =====================================================================

    PresentGraph::PresentGraph(Window& w) : passOptions(makeUnique<RenderPassCreationOptions>()), window(&w) {
        passOptions->color[0].clear[3] = 1.0f;   // 기본: 불투명 검정으로 지움·저장, 깊이 없음
        createSwapchain();
        FrameTrigger::add(this);
    }

    PresentGraph::~PresentGraph(){
        FrameTrigger::remove(this);
    }

    void PresentGraph::setPassOptions(const RenderPassCreationOptions& opts){
        *passOptions = opts;
        ++passOptionsVersion;
    }

    // PresentGraph::execute 는 링크된 백엔드의 번역 단위가 정의합니다(창 대상 패스 객체가 생기면 그쪽으로).
}
