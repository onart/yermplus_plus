#include "yr_app.h"
#include "yr_config.h"
#include "yr_gfx.h"
#include "yr_log.h"
#include "../platform/yr_gui.h"
#include "../audio/yr_audio.h"
#include "yr_update.h"
#include "yr_generic_update.h"
#include "yr_map.h"

#include "yr_unique_ptr.h"

namespace yr {
    struct MainWindowHolder{
        pWindow p;
        explicit MainWindowHolder(const WindowCreationOptions& options): p(Window::create(options)) {}
    };
    
    static MainWindowHolder* mainWindowHolder{};
    static int64_t _frame = 1;
    static std::chrono::steady_clock::time_point _frameStartTime = std::chrono::steady_clock::now();
    static MultiMap<uint64_t, std::function<void()>> finalizers;
    static std::chrono::nanoseconds _frameDeltaTime;
    static std::chrono::steady_clock::time_point _tickEndTime = _frameStartTime;   // 지난 tick 의 끝(tick 사이 = 대기)
    static detail::FrameWindow _frameWindow;
    static const HardwareInfo _hardware = detail::detectHardware();

    const std::chrono::steady_clock::time_point Context::startTime = std::chrono::steady_clock::now();
    const int64_t& Context::frameSN = _frame;
    const std::chrono::steady_clock::time_point& Context::frameStartTime = _frameStartTime;
    const std::chrono::nanoseconds& Context::frameDeltaTime = _frameDeltaTime;
    const HardwareInfo& Context::hardware = _hardware;

    FrameStats Context::frameStats(){
        return _frameWindow.stats();
    }

    std::chrono::steady_clock::duration Context::timeSinceExec(){
        return std::chrono::steady_clock::now() - startTime;
    }

    // 앱 들머리의 엔진 쪽 몸통(창·그래픽스·소리). appMain(앱마다 걸이 — yr_app_main.cpp, spec-17 T5 에서 나눔)이 부릅니다.
    bool Context::startApp(const WindowCreationOptions& options) {
        // 실패 분기에서는 holder 가 창을 정리합니다. 다 성공하면 소유를 넘깁니다.
        auto holder = makeUnique<MainWindowHolder>(options);
        if(!holder->p->isValid()) {
            return false;
        }
        GraphicsConfig graphicsConfig{};
        detail::setGfxTickThread();   // 이 스레드가 tick(병렬 기록 콜백의 금지 함수 검사가 씀)
        if(!Graphics::init(graphicsConfig)) {   // 실패하면 아무것도 남기지 않습니다
            LOGWITH("Failed to initialize graphics device:", backendName());
            return false;
        }
        mainWindowHolder = holder.release();

        AudioConfig audioConfig{};
        if(!Audio::init(audioConfig)) {   // 소리가 없어도 앱은 돕니다
            LOGWITH("Audio is disabled");
        }

        // init codes
        _frameStartTime = std::chrono::steady_clock::now();
        _tickEndTime = _frameStartTime;
        detail::FrameWait::take();   // 시작 전의 대기는 버림
        detail::FrameWait::takeFence();
        return true;
    }

    bool Context::tick(){
        auto tp = std::chrono::steady_clock::now();
        auto dt = tp - _frameStartTime;
        _frameStartTime = tp;
        _frameDeltaTime = std::chrono::duration_cast<std::chrono::nanoseconds>(dt);
        ++_frame;
        // 지난 프레임(지난 tick 시작 → 지금): 대기 = 그 tick 안의 대기 + tick 사이
        _frameWindow.push(std::chrono::duration_cast<std::chrono::nanoseconds>(tp - startTime), _frameDeltaTime,
                          detail::FrameWait::take() + std::chrono::duration_cast<std::chrono::nanoseconds>(tp - _tickEndTime),
                          detail::FrameWait::takeFence());

        if(mainWindowHolder->p->pollEvents()){
            // common finalize here
            for(auto& [k, cb]: finalizers){
                cb();
            }
            finalizers.clear();
            ManagerManager::finalize();   // Updatee(Ticker, 수거·트림 패스)를 내리므로 Updator 보다 먼저
            Audio::free();
            Graphics::free();             // 컴포넌트가 쥔 그래픽스 자원이 정리된 뒤, 창 파괴 전
            Updator::finalize();
            delete mainWindowHolder;
            mainWindowHolder = {};
            return true;
        }

        Audio::collect();
        Updator::update(_frameDeltaTime);
        _tickEndTime = std::chrono::steady_clock::now();

        return false;
    }

    void Context::callOnTerminate(std::function<void()> cb, uint64_t priority){
        finalizers.insert(priority, cb);
    }
}

#ifdef YR_PLATFORM_WEB
#include <emscripten.h>
    void yr::Context::boot(){
        emscripten_set_main_loop([]{ if(tick()) emscripten_cancel_main_loop(); }, 0, false );
    }
#else
    void yr::Context::boot(){
        while(!tick());
    }
#endif
