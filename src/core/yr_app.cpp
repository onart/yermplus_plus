#include "yr_app.h"
#include "yr_config.h"
#include "yr_gfx.h"
#include "yr_log.h"
#include "../platform/yr_gui.h"
#include "../audio/yr_audio.h"
#include "yr_update.h"
#include "yr_generic_update.h"
#ifdef YR_GPU_TEST
#include "../../tests/gpu/yr_gputest.h"   // 시험 앱 타깃 yerm_gputest_<b> 만(src/CMakeLists.txt)
#elif defined(YR_TOOL)
#include "../../tool/ouroboros/yr_tool.h"  // 툴 목표 ouroboros_<b> 만(tool/ouroboros/ouroboros.cmake)
#endif

#include <map>
#include <memory>

namespace yr {
    struct MainWindowHolder{
        pWindow p;
        explicit MainWindowHolder(const WindowCreationOptions& options): p(Window::create(options)) {}
    };
    
    static MainWindowHolder* mainWindowHolder{};
    static int64_t _frame = 1;
    static std::chrono::steady_clock::time_point _frameStartTime = std::chrono::steady_clock::now();
    static std::multimap<uint64_t, std::function<void()>> finalizers;
    static std::chrono::nanoseconds _frameDeltaTime;
    static const HardwareInfo _hardware = detail::detectHardware();

    const std::chrono::steady_clock::time_point Context::startTime = std::chrono::steady_clock::now();
    const int64_t& Context::frameSN = _frame;
    const std::chrono::steady_clock::time_point& Context::frameStartTime = _frameStartTime;
    const std::chrono::nanoseconds& Context::frameDeltaTime = _frameDeltaTime;
    const HardwareInfo& Context::hardware = _hardware;

    std::chrono::steady_clock::duration Context::timeSinceExec(){
        return std::chrono::steady_clock::now() - startTime;
    }

    int Context::appMain(int argc, char** argv) {
        (void)argc; (void)argv;
        GUIConfig cfg{};
        Window::configure(cfg);

#ifdef YR_GPU_TEST
        const WindowCreationOptions options = GpuTest::windowOptions(argc, argv);   // 시험 앱은 기본 숨김(--show 면 보임, spec-04o)
#elif defined(YR_TOOL)
        const WindowCreationOptions options = tool::Tool::windowOptions(argc, argv);  // 툴: 설정의 창 크기, --capture 면 숨김(spec-17)
#else
        WindowCreationOptions options{};
#endif
        // 실패 분기에서는 holder 가 창을 정리합니다. 다 성공하면 소유를 넘깁니다.
        auto holder = std::make_unique<MainWindowHolder>(options);
        if(!holder->p->isValid()) {
            return 1;
        }
        GraphicsConfig graphicsConfig{};
        detail::setGfxTickThread();   // 이 스레드가 tick(병렬 기록 콜백의 금지 함수 검사가 씀)
        if(!Graphics::init(graphicsConfig)) {   // 실패하면 아무것도 남기지 않습니다
            LOGWITH("Failed to initialize graphics device:", backendName());
            return 1;
        }
        mainWindowHolder = holder.release();

        AudioConfig audioConfig{};
        if(!Audio::init(audioConfig)) {   // 소리가 없어도 앱은 돕니다
            LOGWITH("Audio is disabled");
        }

        // init codes
        _frameStartTime = std::chrono::steady_clock::now();
#ifdef YR_GPU_TEST
        GpuTest::start(argc, argv);   // 시험 틀: 블록을 돌리고 끝나면 창을 닫음
#elif defined(YR_TOOL)
        tool::Tool::start(argc, argv);
#endif
        boot();

#ifdef YR_GPU_TEST
        return GpuTest::exitCode();   // 웹은 boot() 가 바로 돌아오므로 뜻이 없음(G8d)
#elif defined(YR_TOOL)
        return tool::Tool::exitCode();
#else
        return 0;
#endif
    }

    bool Context::tick(){
        auto tp = std::chrono::steady_clock::now();
        auto dt = tp - _frameStartTime;
        _frameStartTime = tp;
        _frameDeltaTime = std::chrono::duration_cast<std::chrono::nanoseconds>(dt);
        ++_frame;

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

        return false;
    }

    void Context::callOnTerminate(std::function<void()> cb, uint64_t priority){
        finalizers.insert({priority, cb});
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
