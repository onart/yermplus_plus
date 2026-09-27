#include "../../core/yr_gfx.h"
#include <emscripten/html5_webgl.h>
#include <GLES3/gl3.h>

namespace yr {
    const char* backendName() noexcept { return "webgl"; }

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 아직 동기화 객체가 없어 비어 있습니다 ----------
    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {}
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}
}
