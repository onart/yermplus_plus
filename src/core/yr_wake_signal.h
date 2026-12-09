#ifndef YR_WAKE_SIGNAL_H_
#define YR_WAKE_SIGNAL_H_

#include "yr_time.h"

namespace yr {
    /// 한 스레드가 기다리고 아무 스레드가 깨우는 신호(spec-49 EL — windows 메인 스레드가 이벤트 스레드·Context::wake 를 기다림).
    /// 깨움은 쌓이지 않고 하나만 걸려 있다가 다음 wait 가 먹습니다(자동 되돌림). 기다리는 스레드는 하나.
    /// Windows 는 이벤트 + 고해상도 타이머를 함께 기다려 예정 시각을 sleepUntil 만큼 정확히 지킵니다. 그 밖은 Mutex + ConditionVariable(밀리초).
    class WakeSignal {
    public:
        WakeSignal();
        ~WakeSignal();
        WakeSignal(const WakeSignal&) = delete;
        WakeSignal& operator=(const WakeSignal&) = delete;
        /// 깨웁니다. 아무 스레드에서나.
        void signal();
        /// 깨울 때까지(timed 면 until 까지) 잡니다. 깨워져 돌아왔으면 true, 시간이 다 됐으면 false.
        bool wait(TimePoint until, bool timed);
    private:
        void* impl;
    };
}

#endif // YR_WAKE_SIGNAL_H_
