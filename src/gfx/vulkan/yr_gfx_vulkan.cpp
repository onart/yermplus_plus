#include "../../core/yr_gfx.h"
#include "../../../externals/vulkan/vulkan.h"

static_assert(VK_HEADER_VERSION >= 204, "externals/vulkan 헤더가 예상보다 오래되었습니다.");

namespace yr {
    const char* backendName() noexcept { return "vulkan"; }
}
