#ifndef YR_APP_H_
#define YR_APP_H_

#include "yr_engine_dll.h"
#include <cstdint>
#include "yr_function.h"
#include "yr_hardware.h"
#include "yr_frame_stats.h"
#include "yr_update_profile.h"
#include "yr_time.h"

namespace yr {
    struct WindowCreationOptions;
    struct GpuProfile;
    enum class GpuProfileCompare : uint8_t;
    enum class GfxReason : uint32_t;

    /// 플랫폼 진입점이 호출하는 공통 본체.
    class Context{
    public:
        static int appMain(int argc, char** argv);
        static Duration timeSinceExec();
        // YR_ENGINE_DATA: 동적 꼴(spec-17 T5)에서 엔진 DLL 이 내보냄(정적 꼴은 빈 것)
        YR_ENGINE_DATA static const TimePoint startTime;
        YR_ENGINE_DATA static const TimePoint& frameStartTime;
        YR_ENGINE_DATA static const Duration& frameDeltaTime;
        YR_ENGINE_DATA static const int64_t& frameSN;
        /// 기기 정보(yr_hardware.h). 프로그램이 올라올 때 한 번 판정합니다. 다른 번역 단위의 정적 초기화에서는 읽지 마십시오.
        YR_ENGINE_DATA static const HardwareInfo& hardware;
        /// 최근 1 초 평균 FPS·프레임 시간(대기 뺌)·대기·최대 프레임 시간·펜스 대기(yr_frame_stats.h). 지난 tick 까지의 값입니다.
        static FrameStats frameStats();
        /// 컴포넌트 Manager 타입마다 update 시간(tick 기준 EMA)·살아 있는 수, sort 로 내림차순·상위 top 줄(0 = 전부) — spec-45 V,
        /// yr_update_profile.h. 빌드에서 빠졌거나 꺼 두면 빈 목록과 까닭. 지난 tick 까지의 값입니다. tick 스레드에서.
        static UpdateProfile updateProfile(UpdateProfileSort sort = UpdateProfileSort::TIME, size_t top = 0);
        /// updateProfile 을 yr_log 로 한 줄씩(머리 줄 + 줄마다).
        static void logUpdateProfile(UpdateProfileSort sort = UpdateProfileSort::TIME, size_t top = 10);
        /// update 프로파일 켬/끔(첫 값 켬). 다시 켜면 값을 비우고 새로 쌓습니다. 빌드에서 빠졌으면 무시.
        static void setUpdateProfile(bool on);
        /// EMA 의 N(tick, 기본 60 — α = 2/(N+1)). 0 은 1 로. 빌드에서 빠졌으면 무시.
        static void setUpdateProfileSpan(uint32_t ticks);
        /// GPU 측정 결과(spec-29 GT, yr_gpu_profile.h — 쓰는 곳에서 그 헤더를 포함). 없으면 reason 이 그 까닭.
        static GpuProfile gpuProfile();
        /// GPU 측정 켬/끔(기본 끔, 환경 변수 YR_GPU_PROFILE=1 이면 시작부터 켬). 빌드 스위치가 꺼졌거나 모듈이 없으면 무시.
        static void setGpuProfile(bool on);
        /// GPU 측정 비교 판(yr_gpu_profile.h 머리 주석, 기본 OFF — 환경 변수 YR_GPU_PROFILE_COMPARE=1|2 면 시작부터 FRAME|NODES). 켠 동안
        /// CPU 프레임 시간은 쓰지 마십시오. 빌드 스위치가 꺼졌거나 모듈이 없으면 무시.
        static void setGpuProfileCompare(GpuProfileCompare mode);
        /// 디버그 이름(자원 setDebugName·패스 표시, spec-29 GT ③)을 다는가: 되면 GfxReason::NONE, 아니면 그 까닭(빌드 스위치 꺼짐·모듈 없음·
        /// 백엔드가 못 함 GPU_DEBUG_NAMES 등). 측정 켬/끔과 무관. 그래픽스 장치가 생긴 뒤 뜻이 있음.
        static GfxReason gpuDebugNames();
    public:
        static void callOnTerminate(Function<void()> callback, uint64_t priority = 0);
    private:
        static bool tick();
        static void boot();
        /// 앱 들머리의 엔진 쪽 몸통(창·그래픽스·소리 — yr_app.cpp). appMain(앱마다 걸이 — yr_app_main.cpp, spec-17 T5 에서 나눔)이 부릅니다.
        static bool startApp(const WindowCreationOptions& options);
    };
}

#endif
