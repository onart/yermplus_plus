#include "yr_app.h"
#include "yr_config.h"
#include "yr_debug_param.h"
#include "yr_gfx.h"
#include "yr_gpu_capture.h"
#include "yr_gpu_profile.h"
#include "yr_log.h"
#include "../platform/yr_gui.h"
#include "../platform/yr_storage.h"
#if defined(YR_AUDIO)   // 빌드 옵션 YERM_AUDIO
#include "../audio/yr_audio.h"
#endif
#include "yr_update.h"
#include "yr_generic_update.h"
#include "yr_map.h"
#include "../platform/yr_gui_internal.h"

#include "yr_unique_ptr.h"

#include <cstdlib>

namespace yr {
    struct MainWindowHolder{
        pWindow p;
        explicit MainWindowHolder(const WindowCreationOptions& options): p(Window::create(options)) {}
    };
    
    static MainWindowHolder* mainWindowHolder{};
    static int64_t frame_ = 1;
    static TimePoint frameStartTime_ = TimePoint::now();
    static MultiMap<uint64_t, Function<void()>> finalizers;
    static Duration frameDeltaTime_;
    static TimePoint tickEndTime_ = frameStartTime_;   // 지난 tick 의 끝(tick 사이 = 대기)
    static detail::FrameWindow frameWindow_;
    static const HardwareInfo hardware_ = detail::detectHardware();

    // ---- 대기 루프(spec-49 EL). 원인·홀드 상태는 yr_update.cpp(단위 시험이 이 파일 없이 Updator 를 링크) ----
    static Duration idleTime_{};        // 이번 tick 앞에서 잔 시간
    static Duration idleCredit_{};      // 그 가운데 Updator 의 논리 시각이 클램프 밖에서 나아갈 몫(계획한 잠 길이까지)
#if defined(YR_WAIT_LOOP) && defined(YR_PLATFORM_WEB)
    // 웹은 막아 기다리지 못해 잠이 여러 tick 에 걸칩니다(멈춘 메인 루프 — detail::pauseWindowEvents). 처음 잠든 때와 그때 계획한 깰 시각.
    static bool sleeping_ = false;
    static TimePoint sleepStart_{};
    static TimePoint sleepUntil_{};
    static bool sleepTimed_ = false;
#endif

    void Context::wake(){
        detail::wakeNextTick(WakeReason::WAKE);
        detail::signalWindowEvents();
    }

    Duration Context::idleTime(){
        return idleTime_;
    }

    const TimePoint Context::startTime = TimePoint::now();
    const int64_t& Context::frameSN = frame_;
    const TimePoint& Context::frameStartTime = frameStartTime_;
    const Duration& Context::frameDeltaTime = frameDeltaTime_;
    const HardwareInfo& Context::hardware = hardware_;

    FrameStats Context::frameStats(){
        return frameWindow_.stats();
    }

    Duration Context::timeSinceExec(){
        return TimePoint::now() - startTime;
    }

    // 앱 들머리의 엔진 쪽 몸통(창·그래픽스·소리). appMain(앱마다 걸이 — yr_app_main.cpp, spec-17 T5 에서 나눔)이 부릅니다.
    bool Context::startApp(const WindowCreationOptions& options) {
        // 실패 분기에서는 holder 가 창을 정리합니다. 다 성공하면 소유를 넘깁니다.
        auto holder = makeUnique<MainWindowHolder>(options);
        if(!holder->p->isValid()) {
            return false;
        }
        GraphicsConfig graphicsConfig{};
        {   // 시험·진단: YR_GFX_RECORD_THREADS=N 이면 병렬 기록 스레드 N(기본 0 — 병렬 표시 무시, 앱 설정 자리가 생기면 그쪽이 정함)
#   if defined(_MSC_VER)
#       pragma warning(push)
#       pragma warning(disable: 4996)   // getenv: 읽기만
#   endif
            const char* threads = std::getenv("YR_GFX_RECORD_THREADS");
#   if defined(_MSC_VER)
#       pragma warning(pop)
#   endif
            if(threads) {
                char* end = nullptr;
                const unsigned long n = std::strtoul(threads, &end, 10);
                if(end != threads && !*end && n <= 64) {
                    graphicsConfig.recordThreads = uint32_t(n);
                    LOGWITH("YR_GFX_RECORD_THREADS:", graphicsConfig.recordThreads);
                }
                else LOGWITH("YR_GFX_RECORD_THREADS ignored (0..64):", threads);
            }
        }
        detail::loadGpuCaptureModule();   // 프레임 캡처 모듈(spec-65 FC) — 초기화 중의 자원 만들기부터 잡을 수 있게
        detail::loadGpuProfileModule();   // GPU 측정 모듈은 그래픽스 초기화 전에(spec-29 GT — 필요한 확장·기능을 알림)
        detail::setGfxTickThread();   // 이 스레드가 tick(병렬 기록 콜백의 금지 함수 검사가 씀)
        if(!Graphics::init(graphicsConfig)) {   // 실패하면 아무것도 남기지 않습니다
            LOGWITH("Failed to initialize graphics device:", backendName());
            detail::unloadGpuProfileModule();
            detail::unloadGpuCaptureModule();
            return false;
        }
        mainWindowHolder = holder.release();

#if defined(YR_AUDIO)
        AudioConfig audioConfig{};
        if(!Audio::init(audioConfig)) {   // 소리가 없어도 앱은 돕니다
            LOGWITH("Audio is disabled");
        }
#endif

        // init codes
        frameStartTime_ = TimePoint::now();
        tickEndTime_ = frameStartTime_;
        detail::FrameWait::take();   // 시작 전의 대기는 버림
        detail::FrameWait::takeFence();
        detail::wakeNextTick(WakeReason::WINDOW);   // 첫 tick 은 반드시 한 장(spec-49 EL)
        return true;
    }

    bool Context::tick(){
        // 대기 꼴(spec-49 EL): 쥔 홀드도 쌓인 원인도 없으면 창 사건·wake·다음 주기 예정 시각까지 잡니다.
        // 예정 시각은 Updator 의 논리 시각 차이를 지난 tick 끝(= 지난 update 끝)에서 실시간으로 옮긴 것입니다(notifyNoPresent 의 잠과 같은 셈).
        idleTime_ = Duration::zero();
        idleCredit_ = Duration::zero();
#if defined(YR_WAIT_LOOP) && defined(YR_PLATFORM_WEB)
        // 웹: 잘 때는 메인 루프를 멈추고 이 tick 을 그냥 끝냅니다. 다시 켜진 tick(입력·크기·JS 쪽 값·예정 시각·wake)이 잔 시간을 셉니다.
        if(detail::takeWebWake()) detail::wakeNextTick(WakeReason::ENGINE);
        if(detail::frameHoldCount() == 0 && !detail::wakePending()){
            Duration due{};
            const bool timed = Updator::nextDue(&due);
            const TimePoint until = tickEndTime_ + due;
            const TimePoint now = TimePoint::now();
            if(!sleeping_){
                sleepStart_ = now;
                sleepUntil_ = until;
                sleepTimed_ = timed;
            }
            if(detail::pauseWindowEvents(until, timed)){
                sleeping_ = true;
                return false;
            }
        }
        if(sleeping_){
            sleeping_ = false;
            idleTime_ = TimePoint::now() - sleepStart_;
            idleCredit_ = idleTime_;
            if(sleepTimed_){
                const Duration planned = sleepUntil_ - sleepStart_;
                if(idleCredit_ > planned) idleCredit_ = planned > Duration::zero() ? planned : Duration::zero();
            }
        }
#elif defined(YR_WAIT_LOOP)
        if(detail::frameHoldCount() == 0 && !detail::wakePending()){
            const TimePoint sleepStart = TimePoint::now();
            Duration due{};
            const bool timed = Updator::nextDue(&due);
            detail::waitWindowEvents(tickEndTime_ + due, timed);
            idleTime_ = TimePoint::now() - sleepStart;
            // 논리 시각은 예정 시각까지만 잔 시간으로 나아갑니다(절전 복귀처럼 넘게 잤으면 넘은 몫은 클램프 대상). 예정이 없으면 잔 만큼 모두.
            idleCredit_ = idleTime_;
            if(timed){
                const Duration planned = tickEndTime_ + due - sleepStart;
                if(idleCredit_ > planned) idleCredit_ = planned > Duration::zero() ? planned : Duration::zero();
            }
        }
#endif
        const TimePoint tp = TimePoint::now();
        frameDeltaTime_ = tp - frameStartTime_;
        frameStartTime_ = tp;
        ++frame_;
        // 지난 프레임(지난 tick 시작 → 지금): 대기 = 그 tick 안의 대기 + tick 사이(잔 시간은 빼고 따로 — FrameStats::idleTime)
        frameWindow_.push(tp - startTime, frameDeltaTime_,
                          detail::FrameWait::take() + (tp - tickEndTime_) - idleTime_,
                          detail::FrameWait::takeFence(), idleTime_);
        detail::beginWakeReasons();
        detail::gpuProfileFrameEnd();   // 지난 프레임을 다 냈음 — 늦게 읽기(spec-29 GT)
        detail::gpuCaptureFrameEnd();   // 프레임 캡처의 여닫는 자리(spec-65 FC)

        if(mainWindowHolder->p->pollEvents()){
            // common finalize here
            detail::storageLifecycleSave();   // 앱 설정 자동 저장(spec-55 ST2 — PC 창 닫기·종료 포함, 앱 객체가 내려가기 전)
            for(auto& [k, cb]: finalizers){
                cb();
            }
            finalizers.clear();
            ManagerManager::finalize();   // Updatee(Ticker, 수거·트림 패스)를 내리므로 Updator 보다 먼저
#if defined(YR_AUDIO)
            Audio::free();
#endif
            Graphics::free();             // 컴포넌트가 쥔 그래픽스 자원이 정리된 뒤, 창 파괴 전
            detail::unloadGpuProfileModule();
            detail::unloadGpuCaptureModule();
#if YR_DEBUG_PARAM
            detail::finalizeDebugParam();   // Updatee 를 쥠
#endif
            Updator::finalize();
            delete mainWindowHolder;
            mainWindowHolder = {};
            return true;
        }

        detail::processDeviceLost();   // 지난 tick 에 잃은 디바이스: 회수하고 알림(spec-62). 이 tick 의 갱신은 회수된 뒤를 봄
#if defined(YR_AUDIO)
        Audio::collect();
#endif
        Updator::update(frameDeltaTime_, idleCredit_);
        tickEndTime_ = TimePoint::now();
#if YR_UPDATE_PROFILE
        if(detail::updateProfileOn) detail::foldUpdateProfile(tickEndTime_ - startTime);   // 이 tick 에 쌓인 Manager 시간을 EMA 로(spec-45 V)
#endif

        return false;
    }

    void Context::callOnTerminate(Function<void()> cb, uint64_t priority){
        finalizers.insert(priority, cb);
    }
}

#ifdef YR_PLATFORM_WEB
#include <emscripten.h>
#include "yr_function.h"
    void yr::Context::boot(){
        emscripten_set_main_loop([]{ if(tick()) emscripten_cancel_main_loop(); }, 0, false );
    }
#else
    void yr::Context::boot(){
        while(!tick());
    }
#endif
