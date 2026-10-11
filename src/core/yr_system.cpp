#include "yr_system.h"

#include <thread>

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
#endif

namespace yr {

#if defined(YR_PLATFORM_WINDOWS)
    namespace {
        /// 스레드마다 하나. 처음 잘 때 만들고 스레드가 끝날 때 닫습니다. 만들 수 없으면 nullptr.
        struct HighResTimer {
            HANDLE handle = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            ~HighResTimer() { if(handle) CloseHandle(handle); }
        };

        /// 고해상도 타이머로 d 만큼 잡니다. 타이머가 없으면 false.
        bool waitHighRes(std::chrono::nanoseconds d) {
            thread_local HighResTimer timer;
            if(!timer.handle) return false;
            LARGE_INTEGER due;
            due.QuadPart = -static_cast<LONGLONG>((d.count() + 99) / 100);   // 음수 = 상대 시간, 100ns 단위(올림)
            if(!SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE)) return false;
            WaitForSingleObject(timer.handle, INFINITE);
            return true;
        }
    }

    void sleepUntil(std::chrono::steady_clock::time_point until) {
        const auto d = until - std::chrono::steady_clock::now();
        if(d <= decltype(d)::zero()) return;
        if(!waitHighRes(std::chrono::duration_cast<std::chrono::nanoseconds>(d))) std::this_thread::sleep_until(until);
    }

    void sleepFor(std::chrono::nanoseconds duration) {
        if(duration <= std::chrono::nanoseconds::zero()) return;
        if(!waitHighRes(duration)) std::this_thread::sleep_for(duration);
    }
#else
    void sleepUntil(std::chrono::steady_clock::time_point until) { std::this_thread::sleep_until(until); }
    void sleepFor(std::chrono::nanoseconds duration) { std::this_thread::sleep_for(duration); }
#endif
}
