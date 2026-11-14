#include "yr_update.h"
#include "yr_log.h"
#include "yr_system.h"
#include "yr_frame_stats.h"

#include <vector>
#include <algorithm>
#ifndef NDEBUG
#   include <atomic>
#endif

namespace yr {

    struct UpdateSlot{
        Updatee* owner{};                   // nullptr = 묘비
        std::chrono::nanoseconds period{};
        std::chrono::nanoseconds due{};     // 다음 실행 시각(절대)
        int priority{};
        uint32_t seq{};                     // 등록 순. 전순서의 최종 결정자
    };

    namespace {
        using ns = std::chrono::nanoseconds;

        // 튜닝값. 계약이 아니라서 밖으로 내보내지 않습니다.
        constexpr ns BASE_TICK{1'000'000};      // 주기 양자화 기준 (1ms)
        constexpr ns MAX_DT{250'000'000};       // 죽음의 나선 방지용 전역 상한 (250ms)
        constexpr ns IDLE_INTERVAL{16'666'667}; // 표시가 없을 때 쉬는 최대 간격 (60Hz)

        ns logicalNow{};        // 지금 실행 중인 호출의 논리 시각. 호출 밖에서는 마지막 프레임의 끝.
        uint32_t nextSeq = 0;

        std::vector<UpdateSlot*> heap;      // 최소 힙. (due, priority, seq) 오름차순
        std::vector<UpdateSlot*> perFrame;  // 주기 0. (priority, seq) 정렬 유지
        bool perFrameDirty = false;
        bool noPresent = false;             // 이번 update 에 notifyNoPresent 가 불렸음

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
        ns quantize(ns p){
            if(p <= ns::zero()) return ns::zero();
            ns q = (p / BASE_TICK) * BASE_TICK;
            return q.count() ? q : BASE_TICK;   // 1틱 미만은 1틱으로
        }
    }

    ns Updator::now(){ return logicalNow; }

    void Updator::notifyNoPresent(){ noPresent = true; }

    Updatee::Updatee(ns period, int priority){
        checkThread("Updatee::Updatee");
        internal = new UpdateSlot{};
        internal->owner = this;
        internal->period = quantize(period);
        internal->priority = priority;
        internal->seq = nextSeq++;

        if(internal->period == ns::zero()){
            perFrame.push_back(internal);
            perFrameDirty = true;
            return;
        }
        // 첫 due 는 "등록 시점의 논리 시각 + period". 그 시각이 분할 불변이므로 첫 due 도
        // 불변입니다. 프레임의 끝을 기준으로 잡으면 프레임 경계가 위상에 새어 들어옵니다.
        internal->due = logicalNow + internal->period;
        heap.push_back(internal);
        std::push_heap(heap.begin(), heap.end(), Later{});
    }

    Updatee::~Updatee(){
        checkThread("Updatee::~Updatee");
        internal->owner = nullptr;   // 슬롯 해제는 스케줄러가 합니다
    }

    void Updator::update(ns dt){
        checkThread("Updator::update");
        const auto wallStart = std::chrono::steady_clock::now();
        noPresent = false;
        if(dt < ns::zero()) dt = ns::zero();
        if(dt > MAX_DT)     dt = MAX_DT;          // 전역 클램프

        const ns frameEnd = logicalNow + dt;

        // 1) 주기 작업 — 마감 시각 순. 프레임 경계는 상한으로만 등장하므로,
        //    경과 시간을 어떻게 쪼개든 같은 호출 수열이 나옵니다.
        while(!heap.empty() && heap.front()->due < frameEnd){
            std::pop_heap(heap.begin(), heap.end(), Later{});
            UpdateSlot* s = heap.back();
            heap.pop_back();

            if(!s->owner){ delete s; continue; }   // 묘비 회수

            const ns at = s->due;
            s->due += s->period;                   // at + period. = now + period 로 쓰면 위상이 드리프트합니다

            // update() 가 새 Updatee 를 등록하거나 자기를 파괴할 수 있으므로 먼저 되돌립니다.
            heap.push_back(s);
            std::push_heap(heap.begin(), heap.end(), Later{});

            logicalNow = at;                       // 이 호출의 논리 시각
            s->owner->update(s->period);           // 고정 스텝: 항상 period
        }

        // 2) 프레임 작업 — 주기 작업이 전부 끝난 뒤, 우선순위 순으로 정확히 1회, 실측 dt.
        logicalNow = frameEnd;
        if(perFrameDirty){
            std::sort(perFrame.begin(), perFrame.end(), [](const UpdateSlot* a, const UpdateSlot* b){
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
#if !defined(YR_PLATFORM_WEB)
        if(noPresent){
            noPresent = false;
            while(!heap.empty() && !heap.front()->owner){
                std::pop_heap(heap.begin(), heap.end(), Later{});
                delete heap.back();
                heap.pop_back();
            }
            auto until = wallStart + IDLE_INTERVAL;
            if(!heap.empty()){
                const auto next = std::chrono::steady_clock::now() + (heap.front()->due - logicalNow);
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
        std::vector<UpdateSlot*>{}.swap(heap);
        std::vector<UpdateSlot*>{}.swap(perFrame);
        perFrameDirty = false;
        noPresent = false;
        logicalNow = ns::zero();
        nextSeq = 0;
#ifndef NDEBUG
        threadClaimed = false;
#endif
    }
}
