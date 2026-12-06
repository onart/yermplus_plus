#include "yr_app.h"
#include "yr_config.h"
#include "yr_gfx.h"
#include "yr_gpu_profile.h"
#include "yr_log.h"
#include "../platform/yr_gui.h"
#include "../audio/yr_audio.h"
#include "yr_update.h"
#include "yr_generic_update.h"
#include "yr_map.h"

#include "yr_unique_ptr.h"

#include <cstdlib>

namespace yr {
    struct MainWindowHolder{
        pWindow p;
        explicit MainWindowHolder(const WindowCreationOptions& options): p(Window::create(options)) {}
    };
    
    static MainWindowHolder* mainWindowHolder{};
    static int64_t _frame = 1;
    static TimePoint _frameStartTime = TimePoint::now();
    static MultiMap<uint64_t, Function<void()>> finalizers;
    static Duration _frameDeltaTime;
    static TimePoint _tickEndTime = _frameStartTime;   // 지난 tick 의 끝(tick 사이 = 대기)
    static detail::FrameWindow _frameWindow;
    static const HardwareInfo _hardware = detail::detectHardware();

    const TimePoint Context::startTime = TimePoint::now();
    const int64_t& Context::frameSN = _frame;
    const TimePoint& Context::frameStartTime = _frameStartTime;
    const Duration& Context::frameDeltaTime = _frameDeltaTime;
    const HardwareInfo& Context::hardware = _hardware;

    FrameStats Context::frameStats(){
        return _frameWindow.stats();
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
        detail::loadGpuProfileModule();   // GPU 측정 모듈은 그래픽스 초기화 전에(spec-29 GT — 필요한 확장·기능을 알림)
        detail::setGfxTickThread();   // 이 스레드가 tick(병렬 기록 콜백의 금지 함수 검사가 씀)
        if(!Graphics::init(graphicsConfig)) {   // 실패하면 아무것도 남기지 않습니다
            LOGWITH("Failed to initialize graphics device:", backendName());
            detail::unloadGpuProfileModule();
            return false;
        }
        mainWindowHolder = holder.release();

        AudioConfig audioConfig{};
        if(!Audio::init(audioConfig)) {   // 소리가 없어도 앱은 돕니다
            LOGWITH("Audio is disabled");
        }

        // init codes
        _frameStartTime = TimePoint::now();
        _tickEndTime = _frameStartTime;
        detail::FrameWait::take();   // 시작 전의 대기는 버림
        detail::FrameWait::takeFence();
        return true;
    }

    bool Context::tick(){
        const TimePoint tp = TimePoint::now();
        _frameDeltaTime = tp - _frameStartTime;
        _frameStartTime = tp;
        ++_frame;
        // 지난 프레임(지난 tick 시작 → 지금): 대기 = 그 tick 안의 대기 + tick 사이
        _frameWindow.push(tp - startTime, _frameDeltaTime,
                          detail::FrameWait::take() + (tp - _tickEndTime),
                          detail::FrameWait::takeFence());
        detail::gpuProfileFrameEnd();   // 지난 프레임을 다 냈음 — 늦게 읽기(spec-29 GT)

        if(mainWindowHolder->p->pollEvents()){
            // common finalize here
            for(auto& [k, cb]: finalizers){
                cb();
            }
            finalizers.clear();
            ManagerManager::finalize();   // Updatee(Ticker, 수거·트림 패스)를 내리므로 Updator 보다 먼저
            Audio::free();
            Graphics::free();             // 컴포넌트가 쥔 그래픽스 자원이 정리된 뒤, 창 파괴 전
            detail::unloadGpuProfileModule();
            Updator::finalize();
            delete mainWindowHolder;
            mainWindowHolder = {};
            return true;
        }

        Audio::collect();
        Updator::update(_frameDeltaTime);
        _tickEndTime = TimePoint::now();
#if YR_UPDATE_PROFILE
        if(detail::updateProfileOn) detail::foldUpdateProfile(_tickEndTime - startTime);   // 이 tick 에 쌓인 Manager 시간을 EMA 로(spec-45 V)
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
