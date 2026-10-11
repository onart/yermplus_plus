#include "yr_shared_ptr.h"

namespace yr::detail {

    AnchorMT* acquireAnchor(std::atomic<AnchorMT*>& slot, void* target, std::atomic<uint32_t>* strong) {
        AnchorMT* a = slot.load(std::memory_order_acquire);
        if (!a) {
            AnchorMT* fresh = new AnchorMT(target, strong);
            if (slot.compare_exchange_strong(a, fresh, std::memory_order_acq_rel, std::memory_order_acquire)) { a = fresh; }
            else { delete fresh; }  // 다른 스레드가 먼저 달았음. a 에 그쪽 앵커가 들어 있음
        }
        a->refs.fetch_add(1, std::memory_order_relaxed);
        return a;
    }

    static void spinLock(std::atomic<bool>& busy) {
        while (busy.exchange(true, std::memory_order_acquire)) {
            while (busy.load(std::memory_order_relaxed)) {}
        }
    }

    // target 읽기와 강한 카운터 올리기를 detachAnchor 와 배제합니다. 배제가 없으면 target 을 읽은 직후
    // 다른 스레드가 블록을 지워 해제된 카운터를 건드릴 수 있습니다. 카운터는 0 이 아닐 때만 올리므로
    // 한 번 0 이 된(죽기로 한) 대상은 되살리지 않습니다.
    void* lockAnchor(AnchorMT* a) {
        spinLock(a->busy);
        void* t = a->target.load(std::memory_order_relaxed);
        if (t) {
            uint32_t c = a->strong->load(std::memory_order_relaxed);
            do {
                if (c == 0) { t = nullptr; break; }
            } while (!a->strong->compare_exchange_weak(c, c + 1, std::memory_order_acq_rel, std::memory_order_relaxed));
        }
        a->busy.store(false, std::memory_order_release);
        return t;
    }

    void detachAnchor(AnchorMT* a) {
        spinLock(a->busy);
        a->target.store(nullptr, std::memory_order_release);
        a->busy.store(false, std::memory_order_release);
        if (a->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) { delete a; }
    }
}
