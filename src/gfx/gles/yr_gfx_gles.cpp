#include "../../core/yr_gfx.h"
#include <GLES3/gl3.h>
#include <EGL/egl.h>

namespace yr {
    const char* backendName() noexcept { return "opengles3"; }
}
