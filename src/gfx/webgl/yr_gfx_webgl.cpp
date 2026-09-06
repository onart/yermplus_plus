#include "../../core/yr_gfx.h"
#include <emscripten/html5_webgl.h>
#include <GLES3/gl3.h>

namespace yr {
    const char* backendName() noexcept { return "webgl"; }
}
