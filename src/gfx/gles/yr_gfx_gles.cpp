#include "../../core/yr_gfx.h"
#include "../../core/yr_log.h"
#include "../../platform/yr_gui_internal.h"
#include <GLES3/gl3.h>
#include <EGL/egl.h>
#include <android/native_window.h>

#include <cstdint>

namespace yr {
    const char* backendName() noexcept { return "opengles3"; }

    // ---- 디바이스 (설계 03 U5/U15) -----------------------------------------------------------
    // EGL 디스플레이·컨텍스트·표면은 플랫폼이 창과 함께 만들어 둡니다(GL3 의 GLFW 와 같은 자리).
    // 여기서는 메인 창 컨텍스트를 현재로 두기만 합니다. 표면이 아직 없으면 현재로 못 둘 수 있고,
    // 그러면 정보 로그만 건너뜁니다(present 노드가 표면이 붙은 뒤 다시 붙임).
    static bool loaded = false;

    static bool hasCurrentContext() { return eglGetCurrentContext() != EGL_NO_CONTEXT; }

    bool Graphics::init() {
        if(loaded) return true;
        Window& w = Window::getMainWindow();
        if(!w.isValid()) return false;
        w.setMainThread();
        loaded = true;
        if(hasCurrentContext()) {
            LOGWITH("GLES", reinterpret_cast<const char*>(glGetString(GL_VERSION)), reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
        }
        return true;
    }

    void Graphics::free() {
        if(loaded && hasCurrentContext()) glFinish();
        loaded = false;
    }

    void Graphics::waitDeviceIdle() {
        if(loaded && hasCurrentContext()) glFinish();
    }

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). 제출 순서가 곧 동기화라 비어 있습니다 ---------------
    namespace {
        /// 스왑 간격은 EGLSurface 에 붙으므로 표면이 바뀌면 다시 반영합니다.
        struct PresentData {
            uint32_t surfaceGeneration = 0;   // 마지막으로 반영한 표면 세대
            int interval = -1;                // 마지막으로 반영한 스왑 간격. -1 = 아직
        };
    }

    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {
        delete static_cast<PresentData*>(data);
        data = nullptr;
    }
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // ---- present 노드 (설계 03 U15) ----------------------------------------------------------
    void PresentGraph::createSwapchain() {}   // 기본 프레임버퍼가 EGLSurface 와 함께 있음

    void PresentGraph::execute() {
        Window& w = getWindow();
        const detail::NativeHandle h = detail::nativeHandle(w);
        if(!loaded || !h.window) { status = SurfaceStatus::LOST; return; }   // TERM_WINDOW ~ INIT_WINDOW

        const int width = ANativeWindow_getWidth(static_cast<ANativeWindow*>(h.window));
        const int height = ANativeWindow_getHeight(static_cast<ANativeWindow*>(h.window));
        if(width <= 0 || height <= 0) { status = SurfaceStatus::MINIMIZED; return; }

        w.setMainThread();

        auto p = static_cast<PresentData*>(data);
        if(!p) {
            p = new PresentData;
            data = p;
        }
        const int want = detail::windowGfx(w)->vsync ? 1 : 0;
        if(p->surfaceGeneration != h.surfaceGeneration || p->interval != want) {
            w.glRefreshInterval(want);   // 현재 표면(= 이 창) 기준
            p->surfaceGeneration = h.surfaceGeneration;
            p->interval = want;
        }

        // 그리는 노드가 아직 없으므로 고정색으로 지웁니다.
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, width, height);
        glClearColor(0.1f, 0.2f, 0.3f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        status = w.glPresent() ? SurfaceStatus::READY : SurfaceStatus::DEVICE_LOST;
    }
}
