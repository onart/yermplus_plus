#ifndef YR_APP_H_
#define YR_APP_H_

#include "yr_engine_dll.h"
#include <cstdint>
#include <chrono>
#include <functional>
#include "yr_hardware.h"

namespace yr {
    struct WindowCreationOptions;

    /// 플랫폼 진입점이 호출하는 공통 본체.
    class Context{
    public:
        static int appMain(int argc, char** argv);
        static std::chrono::steady_clock::duration timeSinceExec();
        // YR_ENGINE_DATA: 동적 꼴(spec-17 T5)에서 엔진 DLL 이 내보냄(정적 꼴은 빈 것)
        YR_ENGINE_DATA static const std::chrono::steady_clock::time_point startTime;
        YR_ENGINE_DATA static const std::chrono::steady_clock::time_point& frameStartTime;
        YR_ENGINE_DATA static const std::chrono::nanoseconds& frameDeltaTime;
        YR_ENGINE_DATA static const int64_t& frameSN;
        /// 기기 정보(yr_hardware.h). 프로그램이 올라올 때 한 번 판정합니다. 다른 번역 단위의 정적 초기화에서는 읽지 마십시오.
        YR_ENGINE_DATA static const HardwareInfo& hardware;
    public:
        static void callOnTerminate(std::function<void()> callback, uint64_t priority = 0);
    private:
        static bool tick();
        static void boot();
        /// 앱 들머리의 엔진 쪽 몸통(창·그래픽스·소리 — yr_app.cpp). appMain(앱마다 걸이 — yr_app_main.cpp, spec-17 T5 에서 나눔)이 부릅니다.
        static bool startApp(const WindowCreationOptions& options);
    };
}

#endif
