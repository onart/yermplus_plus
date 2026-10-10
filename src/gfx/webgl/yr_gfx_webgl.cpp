#include "../../core/yr_gfx.h"
#include "../../core/yr_log.h"
#include "../../platform/yr_gui_internal.h"
#include <emscripten/html5.h>
#include <GLES3/gl3.h>

namespace yr {
    const char* backendName() noexcept { return "webgl"; }

    // ---- 디바이스 (설계 03 U5/U12) -----------------------------------------------------------
    // 컨텍스트는 플랫폼이 캔버스와 함께 만들어 둡니다(GL3 의 GLFW 와 같은 자리). 여기서는
    // 메인 창 컨텍스트를 현재로 두기만 합니다. 해제할 것도 없습니다(컨텍스트는 창 파괴와 함께).
    static bool loaded = false;

    bool Graphics::init() {
        if(loaded) return true;
        Window& w = Window::getMainWindow();
        if(!w.isValid()) return false;
        w.setMainThread();
        if(emscripten_webgl_get_current_context() <= 0) {
            LOGWITH("No current WebGL context");
            return false;
        }
        loaded = true;
        LOGWITH("WebGL", reinterpret_cast<const char*>(glGetString(GL_VERSION)), reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
        return true;
    }

    void Graphics::free() {
        if(loaded) glFinish();
        loaded = false;
    }

    void Graphics::waitDeviceIdle() {
        if(loaded) glFinish();
    }

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 제출 순서가 곧 동기화라 비어 있습니다 ---------------
    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {}
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // ---- present 노드 (설계 03 U12) ----------------------------------------------------------
    void PresentGraph::createSwapchain() {}   // 기본 프레임버퍼가 캔버스와 함께 있음

    // present 는 암묵입니다(rAF 콜백이 끝나면 브라우저가 합성). vsync 는 바꿀 수 없어 무시합니다.
    // 탭이 숨으면 rAF 자체가 멈추므로 이 함수가 불리지 않습니다. MINIMIZED 는 크기 0 일 때만.
    // 컨텍스트 소실은 감지만 하고 복구하지 않습니다(설계 03 §3.4).
    void PresentGraph::execute() {
        Window& w = getWindow();
        const detail::NativeHandle h = detail::nativeHandle(w);
        if(!loaded || !h.canvas) { status = SurfaceStatus::LOST; return; }

        w.setMainThread();
        if(emscripten_is_webgl_context_lost(emscripten_webgl_get_current_context())) { status = SurfaceStatus::LOST; return; }

        int width = 0, height = 0;
        emscripten_get_canvas_element_size(h.canvas, &width, &height);
        if(width == 0 || height == 0) { status = SurfaceStatus::MINIMIZED; return; }

        // 그리는 노드가 아직 없으므로 고정색으로 지웁니다.
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, width, height);
        glClearColor(0.1f, 0.2f, 0.3f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        status = SurfaceStatus::READY;
    }
}
