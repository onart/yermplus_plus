#include "yr_app.h"
#include "yr_config.h"
#include "yr_gfx.h"
#include "yr_log.h"
#include "../platform/yr_gui.h"

namespace yr {
    int appMain(int, char**, void* ptr) {
        GUIConfig cfg{};
#if defined(YR_PLATFORM_WINDOWS)
        cfg.threadedPoll = true;
#endif
        Window::configure(cfg);
        pWindow mainWindow = Window::create();
        if(!mainWindow->isValid()) return 1;
        for(int64_t frame = 1;;frame++){
            if(mainWindow->pollEvents()) break;
        }
        return 0;
    }
}
