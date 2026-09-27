#include "../../core/yr_gfx.h"
#include "../../../externals/glad/glad.h" // 어떤 GL 헤더보다 먼저 와야 합니다.

namespace yr {
    const char* backendName() noexcept { return "opengl3"; }

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 아직 동기화 객체가 없어 비어 있습니다 ----------
    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {}
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}
}
