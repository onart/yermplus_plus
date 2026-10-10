#include "../../core/yr_gfx.h"
#include "../../../externals/vulkan/vulkan.h"

static_assert(VK_HEADER_VERSION >= 204, "externals/vulkan 헤더가 예상보다 오래되었습니다.");

namespace yr {
    const char* backendName() noexcept { return "vulkan"; }

    // ---- 디바이스 (설계 03 U5). 아직 디바이스가 없어 비어 있습니다 --------------------------
    bool Graphics::init() { return true; }
    void Graphics::free() {}
    void Graphics::waitDeviceIdle() {}

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 아직 동기화 객체가 없어 비어 있습니다 ----------
    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {}
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // ---- present 노드 (설계 03). 아직 구현 전이라 상태가 LOST 로 남습니다 ---------------------
    void PresentGraph::createSwapchain() {}
    void PresentGraph::execute() {}
}
