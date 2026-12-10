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
    template<class E> class BitFlags;

    /// 이번 tick 이 왜 돌았는가(spec-49 EL). 여럿이 겹칠 수 있어 Context::wakeReasons 는 BitFlags 로 돌려줍니다.
    /// 엔진은 원인만 알리고, 그릴지는 앱·UI 가 정합니다(WINDOW 가 있으면 반드시 한 장).
    enum class WakeReason : uint32_t {
        INPUT  = 1u << 0,   ///< OS 입력·창 사건(키·마우스·글·초점·닫기·놓기·위치·최소화·최대화)
        WINDOW = 1u << 1,   ///< 창 크기 바뀜·노출·복원, 첫 tick — 반드시 한 장 그릴 것
        TIMER  = 1u << 2,   ///< 주기 Updatee 의 예정 시각이 이번 tick 안에 듦
        WAKE   = 1u << 3,   ///< Context::wake(다른 스레드 등)
        ENGINE = 1u << 4,   ///< 엔진 안 결과 전달(합성 입력 injectInput·클립보드·파일 고르기)
        HOLD   = 1u << 5,   ///< FrameHold 를 쥔 것이 있음(대기 꼴이 아닌 앱은 늘 켜짐)
    };

    /// 쥐고 있는 동안 대기 꼴(yr_wait_loop_app, spec-49 EL)의 루프가 자지 않고 계속 tick 합니다(개수 세기).
    /// 애니메이션·트윈·스크롤 관성처럼 "지금은 계속 그려야 함"인 동안 쥡니다. tick 스레드에서 만들고 부숩니다.
    /// 대기 꼴이 아닌 앱에서는 셈만 하고 효과가 없습니다(늘 도는 루프).
    class FrameHold {
    public:
        FrameHold();
        ~FrameHold();
        FrameHold(const FrameHold&) = delete;
        FrameHold& operator=(const FrameHold&) = delete;
    };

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

        /// 대기 꼴(spec-49 EL)의 잠든 루프를 깨웁니다. 아무 스레드에서나 됩니다(스레드 안전). 다음 tick 의 wakeReasons 에 WAKE 가 듭니다.
        /// 대기 꼴이 아닌 앱에서는 원인만 남깁니다.
        static void wake();
        /// 이번 tick 이 돈 까닭(WakeReason, 겹침). tick 스레드에서, update 안에서 읽습니다.
        static BitFlags<WakeReason> wakeReasons();
        /// 이번 tick 바로 앞에서 잔 시간(대기 꼴). 대기 꼴이 아니거나 자지 않았으면 0. frameDeltaTime(클램프 전 실측)에 들어 있습니다.
        static Duration idleTime();
    public:
        static void callOnTerminate(Function<void()> callback, uint64_t priority = 0);
    private:
        static bool tick();
        static void boot();
        /// 앱 들머리의 엔진 쪽 몸통(창·그래픽스·소리 — yr_app.cpp). appMain(앱마다 걸이 — yr_app_main.cpp, spec-17 T5 에서 나눔)이 부릅니다.
        static bool startApp(const WindowCreationOptions& options);
    };

    namespace detail {
        /// 깬 원인을 쌓습니다(spec-49 EL). 쌓인 것은 다음 pollEvents 뒤에 그 tick 의 wakeReasons 가 되고, 쌓인 것이 있으면 루프가 자지 않습니다.
        /// 아무 스레드에서나 됩니다. tick 스레드 밖에서 잠든 루프를 깨우려면 Context::wake 처럼 signalWindowEvents 도 부릅니다.
        void wakeNextTick(WakeReason reason);
        /// 이번 tick 의 원인에 더합니다(tick 스레드 — pollEvents 의 창 사건, Updator 의 주기 작업).
        void addWakeReason(WakeReason reason);
        /// 쌓인 원인이 있는가(아무 스레드).
        bool wakePending();
        /// 쥐어진 FrameHold 개수(tick 스레드).
        /// (이 묶음의 정의는 yr_update.cpp — 단위 시험이 yr_app.cpp 없이 Updator 를 링크합니다.)
        uint32_t frameHoldCount();
        /// tick 시작(잠 뒤, pollEvents 앞): 쌓인 원인을 비워 이번 tick 의 원인으로 삼고, 홀드면 HOLD 를 더합니다(tick 스레드).
        void beginWakeReasons();
        /// 이번 update 에 화면 표시가 있었음(그래픽스 FrameTrigger 가 부름, tick 스레드). 대기 꼴(spec-49 EL)에서 FrameHold 를 쥐었는데
        /// 이것이 없으면 update 끝에서 notifyNoPresent 처럼 쉽니다 — 표시 싱크가 하나도 없어 notifyNoPresent 를 부를 자리가 없을 때도
        /// tick 이 최대 속도로 돌지 않게. 늘 도는 꼴에서는 뜻이 없습니다(표시 없는 오프스크린 일·시험은 그대로 최대 속도).
        void notifyPresented();
    }
}

#endif
