#ifndef YR_APP_H_
#define YR_APP_H_

#include <cstdint>
#include <chrono>
#include <functional>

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
    public:
        static void callOnTerminate(std::function<void()> callback, uint64_t priority = 0);
    private:
        static bool tick();
        static void boot();
    };
}

#endif
