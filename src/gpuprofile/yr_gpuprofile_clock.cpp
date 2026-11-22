#include "yr_gpuprofile.h"
#include "../core/yr_gfx_resource.h"   // GfxReason 값만

#include <cstdio>

// GPU 클럭 읽기(spec-29 GT 비교 판). win: NVIDIA 드라이버가 깔아 두는 nvml.dll(시스템 폴더)을 동적으로 올려 0 번 장치의 코어·메모리
// 현재 클럭을 읽음(링크 없음). 0 번이 그리는 GPU 가 아닐 수 있어 장치 이름을 로그에 남김. 그 밖의 GPU·플랫폼은 없음.
// 모듈이 내려갈 때 nvmlShutdown 을 부르지 않음(프로세스 끝까지 — 다시 올리지 않음).

#if defined(_WIN32)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <windows.h>

namespace yr::gpuprofile::clock {
    namespace {
        // nvml.h 의 꼴(헤더 없이): 돌려주는 값 0 = NVML_SUCCESS, 클럭 종류 0 = NVML_CLOCK_GRAPHICS, 2 = NVML_CLOCK_MEM
        using InitFn = int (*)();
        using ByIndexFn = int (*)(unsigned int, void**);
        using ClockFn = int (*)(void*, int, unsigned int*);
        using NameFn = int (*)(void*, char*, unsigned int);
        constexpr int CLOCK_GRAPHICS = 0;
        constexpr int CLOCK_MEM = 2;
        ClockFn clockInfo = nullptr;
        void* device = nullptr;
    }

    bool open(char* line, uint32_t size) {
        HMODULE m = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!m) {
            std::snprintf(line, size, "clock: nvml.dll not found (NVIDIA only) - no clocks (GfxReason %u)", uint32_t(GfxReason::GPU_PROFILE_CLOCK));
            return false;
        }
        auto init = reinterpret_cast<InitFn>(reinterpret_cast<void*>(GetProcAddress(m, "nvmlInit_v2")));
        auto byIndex = reinterpret_cast<ByIndexFn>(reinterpret_cast<void*>(GetProcAddress(m, "nvmlDeviceGetHandleByIndex_v2")));
        auto name = reinterpret_cast<NameFn>(reinterpret_cast<void*>(GetProcAddress(m, "nvmlDeviceGetName")));
        clockInfo = reinterpret_cast<ClockFn>(reinterpret_cast<void*>(GetProcAddress(m, "nvmlDeviceGetClockInfo")));
        int r = -1;
        if(!init || !byIndex || !clockInfo || (r = init()) != 0 || (r = byIndex(0, &device)) != 0) {
            std::snprintf(line, size, "clock: NVML not usable (result %d) - no clocks (GfxReason %u)", r, uint32_t(GfxReason::GPU_PROFILE_CLOCK));
            clockInfo = nullptr;
            device = nullptr;
            return false;
        }
        char n[96] = {};
        if(name) name(device, n, sizeof(n));
        std::snprintf(line, size, "clock: NVML device 0 %s", n[0] ? n : "?");
        return true;
    }

    bool read(float* gpuMHz, float* memoryMHz) {
        unsigned int a = 0, b = 0;
        if(!clockInfo || !device || clockInfo(device, CLOCK_GRAPHICS, &a) != 0 || clockInfo(device, CLOCK_MEM, &b) != 0) return false;
        *gpuMHz = float(a);
        *memoryMHz = float(b);
        return true;
    }
}
#else
namespace yr::gpuprofile::clock {
    bool open(char* line, uint32_t size) {
        std::snprintf(line, size, "clock: not on this platform yet - no clocks (GfxReason %u)", uint32_t(GfxReason::GPU_PROFILE_CLOCK));
        return false;
    }
    bool read(float*, float*) { return false; }
}
#endif
