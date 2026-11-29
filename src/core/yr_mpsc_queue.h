#ifndef YR_MPSC_QUEUE_H_
#define YR_MPSC_QUEUE_H_

// 여럿이 넣고 하나가 몽땅 꺼내는 큐(MPSC, spec-36 THb).
//
//   push(T&&)              아무 스레드에서나 넣습니다(안 막힘 — 잠금판은 짧게 잠금).
//   drain(Array<T>* out)   소비자 하나만 부릅니다. 지금까지 넣은 것을 넣은 순서대로(생산자마다 FIFO) out 뒤에 붙입니다. 안 막힘.
//   empty()                지금 비었는지(다른 스레드가 넣는 중이면 곧 낡는 값).
//
//   MpscQueue<T>           Mutex + Array<T>. out 이 비어 있으면 잠근 안에서 배열을 바꿔치기만 합니다(복사 없음, out 의 용량을 큐가 다음에 씀).
//                          아니면 잠근 안에서 바꿔치기한 뒤 잠금 밖에서 out 뒤로 옮깁니다.
//   (무잠금 판은 측정에서 모든 생산자 수에 느려 두지 않음 — spec-36 결정 기록 2026-11-29.)
//
// 복사·이동 없음. 소멸자는 남은 원소를 지웁니다(꺼내지 않은 것은 버려짐).

#include "yr_array.h"
#include "yr_mutex.h"

namespace yr {

    template<class T>
    class MpscQueue {
    public:
        MpscQueue() noexcept = default;
        MpscQueue(const MpscQueue&) = delete;
        MpscQueue& operator=(const MpscQueue&) = delete;

        void push(T&& v) {
            LockGuard g(mutex_);
            items_.pushBack(static_cast<T&&>(v));
        }

        void drain(Array<T>* out) {
            if (out->empty()) {
                LockGuard g(mutex_);
                out->swap(items_);
                return;
            }
            Array<T> got;
            {
                LockGuard g(mutex_);
                got.swap(items_);
            }
            for (T& v : got) { out->pushBack(static_cast<T&&>(v)); }
        }

        bool empty() const {
            LockGuard g(mutex_);
            return items_.empty();
        }

    private:
        mutable Mutex mutex_;
        Array<T> items_;
    };

}

#endif // YR_MPSC_QUEUE_H_
