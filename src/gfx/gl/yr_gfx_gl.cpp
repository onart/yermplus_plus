#include "../../core/yr_gfx.h"
#include "../../../externals/glad/glad.h" // 어떤 GL 헤더보다 먼저 와야 합니다.

namespace yr {
    const char* backendName() noexcept { return "opengl3"; }

    // ---- 디바이스 (설계 03 U5). 아직 디바이스가 없어 비어 있습니다 --------------------------
    bool Graphics::init() { return true; }
    void Graphics::free() {}
    void Graphics::waitDeviceIdle() {}

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 아직 동기화 객체가 없어 비어 있습니다 ----------
    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {}
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}
}
