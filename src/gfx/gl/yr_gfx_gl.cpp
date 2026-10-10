#include "../../core/yr_gfx.h"
#include "../../core/yr_log.h"
#include "../../platform/yr_gui_internal.h"
#include "../../../externals/glad/glad.h" // 어떤 GL 헤더보다 먼저 와야 합니다.
#define GLFW_INCLUDE_NONE                  // GL 선언은 glad 가 합니다
#include "../../../externals/glfw/include/GLFW/glfw3.h"

#include <cstdint>

namespace yr {
    const char* backendName() noexcept { return "opengl3"; }

    // ---- 디바이스 (설계 03 U5/U6) ------------------------------------------------------------
    // 컨텍스트는 창과 함께 GLFW 가 만들어 둡니다. 여기서는 메인 창 컨텍스트를 tick 스레드에
    // 붙이고 함수 포인터를 읽기만 합니다. 해제할 것도 없습니다(컨텍스트는 창 파괴와 함께).
    static bool loaded = false;

    bool Graphics::init() {
        if(loaded) return true;
        Window& w = Window::getMainWindow();
        if(!w.isValid()) return false;
        w.setMainThread();
        if(!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
            LOGWITH("Failed to load GL functions");
            return false;
        }
        loaded = true;
        LOGWITH("GL", reinterpret_cast<const char*>(glGetString(GL_VERSION)), reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
        return true;
    }

    void Graphics::free() {
        if(loaded) glFinish();
        loaded = false;
    }

    void Graphics::waitDeviceIdle() {
        if(loaded) glFinish();
    }

    // ---- GfxGraph 백엔드 훅 (설계 03 U4). GL 은 제출 순서가 곧 동기화라 비어 있습니다 -----
    void GfxGraph::createBackend() {}
    void GfxGraph::destroyBackend() {}
    void* GfxGraph::linkSync(GfxGraph&, GfxGraph&) { return nullptr; }
    void GfxGraph::unlinkSync(GfxGraph&, GfxGraph&, void*) {}

    // ---- present 노드 (설계 03 U6) -----------------------------------------------------------
    void PresentGraph::createSwapchain() {}   // 기본 프레임버퍼가 창과 함께 있음

    // data 는 이 창에 마지막으로 반영한 스왑 간격을 정수로 듭니다(0 = 아직 반영 안 함, 1 = 끔, 2 = 켬).
    // createBackend 가 nullptr 로 두므로 첫 프레임에 반드시 한 번 반영됩니다.
    void PresentGraph::execute() {
        Window& w = getWindow();
        const detail::NativeHandle h = detail::nativeHandle(w);
        if(!loaded || !h.glfwWindow) { status = SurfaceStatus::LOST; return; }

        int width = 0, height = 0;
        glfwGetFramebufferSize(static_cast<GLFWwindow*>(h.glfwWindow), &width, &height);
        if(width == 0 || height == 0) { status = SurfaceStatus::MINIMIZED; return; }

        w.setMainThread();

        const bool vsync = detail::windowGfx(w)->vsync;
        const uintptr_t want = vsync ? 2 : 1;
        if(reinterpret_cast<uintptr_t>(data) != want) {
            w.glRefreshInterval(vsync ? 1 : 0);   // 현재 컨텍스트(= 이 창) 기준
            data = reinterpret_cast<void*>(want);
        }

        // 그리는 노드가 아직 없으므로 고정색으로 지웁니다.
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, width, height);
        glClearColor(0.1f, 0.2f, 0.3f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        w.glPresent();
        status = SurfaceStatus::READY;
    }
}
