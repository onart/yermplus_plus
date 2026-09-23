#include "yr_app.h"
#include "yr_config.h"
#include "yr_gfx.h"
#include "yr_log.h"
#include "../platform/yr_gui.h"

#include <map>

namespace yr {
    struct MainWindowHolder{
        pWindow p;
        explicit MainWindowHolder(const WindowCreationOptions& options): p(Window::create(options)) {}
    };
    
    static MainWindowHolder* mainWindowHolder{};
    static int64_t _frame = 1;
    static std::chrono::steady_clock::time_point _frameStartTime = std::chrono::steady_clock::now();
    static std::multimap<uint64_t, std::function<void()>> finalizers;

    const std::chrono::steady_clock::time_point Context::startTime = std::chrono::steady_clock::now();
    const int64_t& Context::frameSN = _frame;
    const std::chrono::steady_clock::time_point& Context::frameStartTime = _frameStartTime;

    std::chrono::steady_clock::duration Context::timeSinceExec(){
        return std::chrono::steady_clock::now() - startTime;
    }

    int Context::appMain(int, char**) {
        GUIConfig cfg{};
#if defined(YR_PLATFORM_WINDOWS)
        cfg.threadedPoll = true;
#endif
        Window::configure(cfg);

        WindowCreationOptions options{};
        mainWindowHolder = new MainWindowHolder(options);
        if(!mainWindowHolder->p->isValid()) {
            delete mainWindowHolder;
            mainWindowHolder = {};
            return 1;
        }
        
        // init codes
        boot();

        return 0;
    }

    bool Context::tick(){
        _frameStartTime = std::chrono::steady_clock::now();
        ++_frame;

        if(mainWindowHolder->p->pollEvents()){
            // common finalize here
            for(auto& [k, cb]: finalizers){
                cb();
            }
            finalizers.clear();
            delete mainWindowHolder;
            mainWindowHolder = {};
            return true;
        }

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
