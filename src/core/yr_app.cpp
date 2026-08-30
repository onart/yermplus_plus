#include "core/yr_app.h"
#include "core/yr_config.h"
#include "core/yr_gfx.h"
#include "core/yr_log.h"

namespace yr {
    int appMain(int, char**) {
        YR_LOG("yermplus_plus  platform=%s  backend=%s\n", YR_PLATFORM_NAME, backendName());
        return 0;
    }
}
