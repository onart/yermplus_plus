#include "../../core/yr_gfx.h"
#include "../../../externals/glad/glad.h" // 어떤 GL 헤더보다 먼저 와야 합니다.

namespace yr {
    const char* backendName() noexcept { return "opengl3"; }
}
