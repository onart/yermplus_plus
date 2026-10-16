#ifndef YR_APP_H_
#define YR_APP_H_

#include <cstdint>
#include <chrono>
#include <functional>
#include "yr_hardware.h"

namespace yr {
    /// 플랫폼 진입점이 호출하는 공통 본체.
    class Context{
    public:
        static int appMain(int argc, char** argv);
        static std::chrono::steady_clock::duration timeSinceExec();
        static const std::chrono::steady_clock::time_point startTime;
        static const std::chrono::steady_clock::time_point& frameStartTime;
        static const std::chrono::nanoseconds& frameDeltaTime;
        static const int64_t& frameSN;
        /// 기기 정보(yr_hardware.h). 프로그램이 올라올 때 한 번 판정합니다. 다른 번역 단위의 정적 초기화에서는 읽지 마십시오.
        static const HardwareInfo& hardware;
    public:
        static void callOnTerminate(std::function<void()> callback, uint64_t priority = 0);
    private:
        static bool tick();
        static void boot();
    };
}

#endif
