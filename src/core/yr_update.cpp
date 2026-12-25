#include "yr_update.h"
#include "yr_log.h"
#include "yr_system.h"
#include "yr_frame_stats.h"
#include "yr_app.h"
#include "yr_bitflags.h"

#include "yr_array.h"
#include "yr_algorithm.h"
#include <atomic>

namespace yr {

    struct UpdateSlot{
        Updatee* owner{};                   // nullptr = 묘비
        Duration period{};
        Duration due{};     // 다음 실행 시각(절대)
        int priority{};
        uint32_t seq{};                     // 등록 순. 전순서의 최종 결정자
    };

    namespace {

        // 튜닝값. 계약이 아니라서 밖으로 내보내지 않습니다.
        constexpr Duration BASE_TICK = Duration::ns(1'000);          // 주기 양자화 기준 (1µs — 60Hz 16,667µs 같은 주기를 담음)
        constexpr Duration MAX_DT = Duration::ns(250'000'000);       // 죽음의 나선 방지용 전역 상한 (250ms)
        constexpr Duration IDLE_INTERVAL = Duration::ns(16'666'667); // 표시가 없을 때 쉬는 최대 간격 (60Hz)

        Duration logicalNow{};        // 지금 실행 중인 호출의 논리 시각. 호출 밖에서는 마지막 프레임의 끝.
        uint32_t nextSeq = 0;

        Array<UpdateSlot*> heap;      // 최소 힙. (due, priority, seq) 오름차순
        Array<UpdateSlot*> perFrame;  // 주기 0. (priority, seq) 정렬 유지
        bool perFrameDirty = false;
        bool noPresent = false;             // 이번 update 에 notifyNoPresent 가 불렸음
        bool presented = false;             // 이번 update 에 detail::notifyPresented 가 불렸음(spec-49 EL)

        // 최소 힙이므로 비교자는 "a 가 뒤에 와야 하면 true".
        // 소유자가 죽어도 키는 슬롯에 남으므로 비교 결과가 도중에 바뀌지 않습니다.
        struct Later{
            bool operator()(const UpdateSlot* a, const UpdateSlot* b) const {
                if(a->due      != b->due)      return a->due      > b->due;
                if(a->priority != b->priority) return a->priority > b->priority;
                return a->seq > b->seq;
            }
        };

#ifndef NDEBUG
        // Updator 는 하나이고 한 스레드에서만 돕니다. 락은 두지 않는 대신, 제일 먼저 만진
        // 스레드를 주인으로 기록하고 이후 다른 스레드가 들어오면 로그만 남깁니다(막지 않음).
        // finalize 로 주인을 놓아주지만 옛 주인의 thread_local 은 남으므로, 재시작 후
        // 주인이 바뀌는 경우까지는 잡지 못합니다. 디버그 보조 이상을 의도하지 않습니다.
        thread_local bool isUpdatorThread = false;
        std::atomic_bool threadClaimed{false};

        void checkThread(const char* what){
            if(isUpdatorThread) return;
            bool expected = false;
            if(threadClaimed.compare_exchange_strong(expected, true)){ isUpdatorThread = true; return; }
            LOGWITH("Updator is single-threaded, but touched from another thread:", what);
        }
#else
        inline void checkThread(const char*){}
#endif

        // 양자화는 내림. 주기가 의도보다 길어지는 것보다 짧아지는 쪽이 예측하기 쉽습니다.
        Duration quantize(Duration p){
            if(p <= Duration::zero()) return Duration::zero();
            Duration q = BASE_TICK * (p / BASE_TICK);
            return q.nanoseconds() ? q : BASE_TICK;   // 1틱 미만은 1틱으로
        }
    }

    Duration Updator::now(){ return logicalNow; }

    // ---- 대기 루프의 원인·홀드(spec-49 EL) ----
    // Context(yr_app.cpp)의 것이지만 여기 둡니다 — Updator 가 주기 작업에서 TIMER 를 더하고, 단위 시험은 yr_app.cpp 없이 이 파일을 링크합니다.
    namespace {
        std::atomic<uint32_t> pendingWake{0};   // 쌓인 원인(아무 스레드). tick 시작(잠 뒤)에 비워 그 tick 의 원인이 됨. 0 이 아니면 자지 않음
        uint32_t tickReasons = 0;               // 이번 tick 의 원인(tick 스레드)
        uint32_t holdCount = 0;                 // 쥐어진 FrameHold(tick 스레드)
    }

    void detail::wakeNextTick(WakeReason reason){
        pendingWake.fetch_or(uint32_t(reason), std::memory_order_release);
    }

    void detail::addWakeReason(WakeReason reason){
        tickReasons |= uint32_t(reason);
    }

    bool detail::wakePending(){
        return pendingWake.load(std::memory_order_acquire) != 0;
    }

    void detail::notifyPresented(){ presented = true; }

    uint32_t detail::frameHoldCount(){
        return holdCount;
    }

    void detail::beginWakeReasons(){
        tickReasons = pendingWake.exchange(0, std::memory_order_acq_rel);
#if defined(YR_WAIT_LOOP)
        if(holdCount) tickReasons |= uint32_t(WakeReason::HOLD);
#else
        tickReasons |= uint32_t(WakeReason::HOLD);   // 늘 도는 루프 = 홀드가 늘 하나 쥐어진 대기 루프
#endif
    }

    FrameHold::FrameHold(){ ++holdCount; }
    FrameHold::~FrameHold(){ --holdCount; }

    BitFlags<WakeReason> Context::wakeReasons(){
        BitFlags<WakeReason> r{};
        // BitFlags 는 정수에서 만드는 길이 없어 비트마다 붙입니다(spec-14 F).
        const WakeReason all[] = { WakeReason::INPUT, WakeReason::WINDOW, WakeReason::TIMER, WakeReason::WAKE, WakeReason::ENGINE, WakeReason::HOLD };
        for(const WakeReason e : all) if(tickReasons & uint32_t(e)) r |= e;
        return r;
    }

    void Updator::notifyNoPresent(){ noPresent = true; }

    bool Updator::nextDue(Duration* fromNow){
        checkThread("Updator::nextDue");
        while(!heap.empty() && !heap.front()->owner){
            yr::popHeap(heap.begin(), heap.end(), Later{});
            delete heap.back();
            heap.popBack();
        }
        if(heap.empty()) return false;
        *fromNow = heap.front()->due - logicalNow;
        return true;
    }

    Updatee::Updatee(Duration period, int priority){
        checkThread("Updatee::Updatee");
        internal = new UpdateSlot{};
        internal->owner = this;
        internal->period = quantize(period);
        internal->priority = priority;
        internal->seq = nextSeq++;

        if(internal->period == Duration::zero()){
            perFrame.pushBack(internal);
            perFrameDirty = true;
            return;
        }
        // 첫 due 는 "등록 시점의 논리 시각 + period". 그 시각이 분할 불변이므로 첫 due 도
        // 불변입니다. 프레임의 끝을 기준으로 잡으면 프레임 경계가 위상에 새어 들어옵니다.
        internal->due = logicalNow + internal->period;
        heap.pushBack(internal);
        yr::pushHeap(heap.begin(), heap.end(), Later{});
    }

    Updatee::~Updatee(){
        checkThread("Updatee::~Updatee");
        internal->owner = nullptr;   // 슬롯 해제는 스케줄러가 합니다
    }

    void Updator::update(Duration dt, Duration idle){
        checkThread("Updator::update");
        const TimePoint wallStart = TimePoint::now();
        noPresent = false;
        presented = false;
        if(dt < Duration::zero()) dt = Duration::zero();
        if(idle < Duration::zero()) idle = Duration::zero();
        if(idle > dt)       idle = dt;
        Duration busy = dt - idle;                      // 잔 시간 밖(클램프 대상)
        if(busy > MAX_DT)   busy = MAX_DT;
        if(dt > MAX_DT)     dt = MAX_DT;          // 전역 클램프(프레임 작업이 받는 dt)

        const Duration frameEnd = logicalNow + busy + idle;   // 잔 시간은 클램프 밖(spec-49 EL — 예정 시각까지 잤으면 그 작업이 이번에 돎)

        // 1) 주기 작업 — 마감 시각 순. 프레임 경계는 상한으로만 등장하므로,
        //    경과 시간을 어떻게 쪼개든 같은 호출 수열이 나옵니다.
        while(!heap.empty() && heap.front()->due < frameEnd){
            yr::popHeap(heap.begin(), heap.end(), Later{});
            UpdateSlot* s = heap.back();
            heap.popBack();

            if(!s->owner){ delete s; continue; }   // 묘비 회수
            detail::addWakeReason(WakeReason::TIMER);   // 이번 tick 의 원인(spec-49 EL). 프레임 작업보다 먼저라 그쪽에서 보임

            const Duration at = s->due;
            s->due += s->period;                   // at + period. = now + period 로 쓰면 위상이 드리프트합니다

            // update() 가 새 Updatee 를 등록하거나 자기를 파괴할 수 있으므로 먼저 되돌립니다.
            heap.pushBack(s);
            yr::pushHeap(heap.begin(), heap.end(), Later{});

            logicalNow = at;                       // 이 호출의 논리 시각
            s->owner->update(s->period);           // 고정 스텝: 항상 period
        }

        // 2) 프레임 작업 — 주기 작업이 전부 끝난 뒤, 우선순위 순으로 정확히 1회, 실측 dt.
        logicalNow = frameEnd;
        if(perFrameDirty){
            yr::sort(perFrame.begin(), perFrame.end(), [](const UpdateSlot* a, const UpdateSlot* b){
                return a->priority != b->priority ? a->priority < b->priority : a->seq < b->seq;
            });
            perFrameDirty = false;
        }
        const size_t n = perFrame.size();           // 이 프레임에 등록된 것은 다음 프레임부터
        for(size_t i = 0; i < n; i++){
            UpdateSlot* s = perFrame[i];
            if(s->owner) s->owner->update(dt);
        }

        // 묘비 회수. 안정 압축이라 정렬이 유지됩니다.
        size_t w = 0;
        for(size_t i = 0; i < perFrame.size(); i++){
            if(perFrame[i]->owner) perFrame[w++] = perFrame[i];
            else delete perFrame[i];
        }
        perFrame.resize(w);
        // logicalNow 는 이미 frameEnd 입니다(프레임 작업 직전에 놓았고 그 뒤로 바뀌지 않음).

        // 3) 표시가 없었으면 쉼. 다음 주기 작업 예정 시각(논리 시각 차이를 실시간으로 옮김)과
        //    시작 + 1/60초 중 이른 쪽까지. 맨 앞의 묘비는 예정 시각을 당기지 않게 먼저 걷어 냅니다.
#if defined(YR_WAIT_LOOP)
        // 쥔 홀드가 없으면 tick 앞의 대기가 맡음(spec-49 EL). 쥐었는데 표시가 없었으면 쉼 — 표시 싱크가 없으면 notifyNoPresent 를
        // 부를 자리(FrameTrigger)도 없어, 그리지 않고 홀드만 쥔 앱이 최대 속도로 돌았음(EL4 waitloop 홀드 단계에서 PC 초당 약 90만 tick).
        if(detail::frameHoldCount() == 0) noPresent = false;
        else if(!presented) noPresent = true;
#endif
#if !defined(YR_PLATFORM_WEB)
        if(noPresent){
            noPresent = false;
            while(!heap.empty() && !heap.front()->owner){
                yr::popHeap(heap.begin(), heap.end(), Later{});
                delete heap.back();
                heap.popBack();
            }
            auto until = wallStart + IDLE_INTERVAL;
            if(!heap.empty()){
                const TimePoint next = TimePoint::now() + (heap.front()->due - logicalNow);
                if(next < until) until = next;
            }
            detail::FrameWait wait;   // 프레임 통계의 대기(yr_frame_stats.h)
            sleepUntil(until);   // Windows 는 고해상도 타이머(기본 잠은 15.6ms 격자)
        }
#endif
    }

    void Updator::finalize(){
        checkThread("Updator::finalize");
        for(UpdateSlot* s : heap){
            if(s->owner){ LOGWITH("Updatee", (void*)s->owner, "should have been destroyed"); }
            delete s;
        }
        for(UpdateSlot* s : perFrame){
            if(s->owner){ LOGWITH("Updatee", (void*)s->owner, "should have been destroyed"); }
            delete s;
        }
        Array<UpdateSlot*>{}.swap(heap);
        Array<UpdateSlot*>{}.swap(perFrame);
        perFrameDirty = false;
        noPresent = false;
        presented = false;
        logicalNow = Duration::zero();
        if(holdCount){ LOGWITH("FrameHold", holdCount, "should have been released"); }
        pendingWake.store(0);
        tickReasons = 0;
        nextSeq = 0;
#ifndef NDEBUG
        threadClaimed = false;
#endif
    }
}
