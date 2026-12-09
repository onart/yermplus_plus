#include "yr_wake_signal.h"

// 대기 루프(spec-49 EL). yr_system(바탕, 단위 시험이 플랫폼 정의 없이 컴파일)과 떼어 둡니다 — Windows 밖 판이 Mutex 에 기댐.

#if defined(YR_PLATFORM_WINDOWS)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <Windows.h>
#   ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#       define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002   // Windows 10 1803 SDK 부터
#   endif
#else
#   include "yr_mutex.h"
#endif

namespace yr {

#if defined(YR_PLATFORM_WINDOWS)
    namespace {
        struct WakeSignalWin {
            HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);   // 자동 되돌림
            // 고해상도가 안 되면(1803 이전) 보통 타이머(타이머 틱 격자)
            HANDLE timer = [] {
                HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
                return t ? t : CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
            }();
            ~WakeSignalWin() {
                if(event) CloseHandle(event);
                if(timer) CloseHandle(timer);
            }
        };
    }

    WakeSignal::WakeSignal() : impl(new WakeSignalWin) {}

    WakeSignal::~WakeSignal() {
        delete static_cast<WakeSignalWin*>(impl);
    }

    void WakeSignal::signal() {
        SetEvent(static_cast<WakeSignalWin*>(impl)->event);
    }

    bool WakeSignal::wait(TimePoint until, bool timed) {
        WakeSignalWin* w = static_cast<WakeSignalWin*>(impl);
        if(!timed) return WaitForSingleObject(w->event, INFINITE) == WAIT_OBJECT_0;
        const Duration d = until - TimePoint::now();
        if(d <= Duration::zero()) return WaitForSingleObject(w->event, 0) == WAIT_OBJECT_0;
        LARGE_INTEGER due;
        due.QuadPart = -static_cast<LONGLONG>((d.nanoseconds() + 99) / 100);   // 음수 = 상대 시간, 100ns 단위(올림)
        if(!w->timer || !SetWaitableTimer(w->timer, &due, 0, nullptr, nullptr, FALSE)) {
            const DWORD ms = static_cast<DWORD>((d.nanoseconds() + 999'999) / 1'000'000);   // 타이머가 없으면 밀리초 시간 제한
            return WaitForSingleObject(w->event, ms) == WAIT_OBJECT_0;
        }
        const HANDLE both[2] = { w->event, w->timer };
        const DWORD r = WaitForMultipleObjects(2, both, FALSE, INFINITE);
        if(r == WAIT_OBJECT_0) {
            CancelWaitableTimer(w->timer);
            return true;
        }
        return false;
    }
#else
    namespace {
        struct WakeSignalCv {
            Mutex m;
            ConditionVariable cv;
            bool flag = false;   // m 아래
        };
    }

    WakeSignal::WakeSignal() : impl(new WakeSignalCv) {}

    WakeSignal::~WakeSignal() {
        delete static_cast<WakeSignalCv*>(impl);
    }

    void WakeSignal::signal() {
        WakeSignalCv* w = static_cast<WakeSignalCv*>(impl);
        {
            LockGuard<Mutex> lock(w->m);
            w->flag = true;
        }
        w->cv.notifyOne();
    }

    bool WakeSignal::wait(TimePoint until, bool timed) {
        WakeSignalCv* w = static_cast<WakeSignalCv*>(impl);
        LockGuard<Mutex> lock(w->m);
        while(!w->flag) {
            if(!timed) { w->cv.wait(lock); continue; }
            const Duration d = until - TimePoint::now();
            if(d <= Duration::zero()) return false;
            w->cv.waitFor(lock, static_cast<uint32_t>((d.nanoseconds() + 999'999) / 1'000'000));   // 밀리초 올림
        }
        w->flag = false;
        return true;
    }
#endif
}
