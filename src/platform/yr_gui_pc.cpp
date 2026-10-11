#include "yr_gui.h"
#include "yr_gui_internal.h"
#include "../../externals/glfw/include/GLFW/glfw3.h"
#include "../core/yr_log.h"
#include <cstdint>
#include <atomic>
#include <thread>

// PC (windows, linux) 구현. CMake 가 이 파일만 고르므로, 다른 플랫폼으로 새어 들어오면
// 링크 단계가 아니라 여기서 바로 걸립니다.
#if !(defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX))
#   error "yr_gui_pc.cpp 은 PC (windows, linux) 전용입니다. src/gui/sources.cmake 의 플랫폼 선택을 확인하십시오."
#endif

namespace yr {

    struct WindowValue{
    private:
    public:
        GLFWwindow* handle{};
        int width, height;
        bool active = false;
        bool minimized = false;
        bool WSItrigger = false; // 이후 graphics 객체를 알고 있는 WSI 객체(내 플래그)로 대체 예정
        bool closed = false;
        detail::WindowGfx gfx{};
        inline static std::atomic_uint32_t GLFWinstances = 0;
        inline static std::thread* pollThread{};
        inline static GUIConfig config{};
        struct Event{
            int type;
            union {
                struct {int key, scancode, action, modifiers;} key;
                struct {int key, action, modifiers;} mouseButton;
                struct {double x, y;} mousePos;
                struct {double nx, ny;} mouseScroll;
                struct {bool b;} minimize;
            }payload;
        };
    };

    static WindowValue* mainWindowH = nullptr;

    inline static void logGLFWError(const char* desc){
        const char* err{};
        glfwGetError(&err);
        if(!err) err = "unknown error";
        LOGRAW(desc, ':', err);
    }

    static void windowSizeCallback(GLFWwindow* p, int w, int h){
        WindowValue* v = (WindowValue*)glfwGetWindowUserPointer(p);
        v->width = w;
        v->height = h;
        v->WSItrigger = true;
    }

    static void keyCallback(GLFWwindow* p, int key, int scancode, int action, int modifiers){
        //WindowValue* v = (WindowValue*)glfwGetWindowUserPointer(p);
        LOGWITH((uint64_t)p, key, scancode, action, modifiers);
    }

    static void mouseButtonCallback(GLFWwindow* p, int key, int action, int modifiers){
        //WindowValue* v = (WindowValue*)glfwGetWindowUserPointer(p);
        LOGWITH((uint64_t)p, key, action, modifiers);
    }

    static void mousePosCallback(GLFWwindow* p, double x, double y){
        //WindowValue* v = (WindowValue*)glfwGetWindowUserPointer(p);
        LOGWITH((uint64_t)p, x, y);
    }

    static void scrollCallback(GLFWwindow* p, double nx, double ny){
        //WindowValue* v = (WindowValue*)glfwGetWindowUserPointer(p);
        LOGWITH((uint64_t)p, nx, ny);
    }

    static void windowFocusCallback(GLFWwindow* p, int focused){
        WindowValue* v = (WindowValue*)glfwGetWindowUserPointer(p);
        v->active = (bool)focused;
        LOGWITH((uint64_t)p, focused);
    }

    static void windowMinimizedCallback(GLFWwindow* p, int minimized){
        WindowValue* v = (WindowValue*)glfwGetWindowUserPointer(p);
        if(minimized != v->minimized){
            v->WSItrigger = true;
            v->minimized = (bool)minimized;
        }
        LOGWITH((uint64_t)p, minimized);
    }

    static void windowCloseCallback(GLFWwindow* p){
        WindowValue* v = (WindowValue*)glfwGetWindowUserPointer(p);
        v->closed = true;
    }

    pWindow::pWindow(void* p){
        handle.p = p;
    }

    void Window::configure(const GUIConfig& cfg){
        if(WindowValue::GLFWinstances != 0u){
            LOGWITH("GUI config can be set only when there are no windows");
            return;
        }
        WindowValue::config = cfg;
        if(cfg.threadedPoll){
            /*
            WindowValue::pollThread = new std::thread([](){
                
            });
            */
        }
    }

    pWindow Window::create(const WindowCreationOptions& options){
        if(!glfwInit()){
            LOGHERE;
            logGLFWError("Failed to initialize GLFW");
            return pWindow(nullptr);
        }

        glfwWindowHint(GLFW_DECORATED, options.decorated);
        glfwWindowHint(GLFW_RESIZABLE, options.resizable);
        glfwWindowHint(GLFW_VISIBLE, false);

#if defined(YR_USE_VULKAN) || defined(YR_USE_D3D11) || defined(YR_USE_D3D12)
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
#elif defined(YR_USE_GL3)
        glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_API);
        glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, 1);
		glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
		glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#else
#error "unexpected preprocess time branch"
#endif
        GLFWwindow* window = glfwCreateWindow(options.width, options.height, options.titleu8, nullptr, nullptr);
        if(!window){
            LOGHERE;
            logGLFWError("Failed to create GLFW window");
            return pWindow(nullptr);
        }
        WindowValue* newV = new WindowValue;
        newV->handle = window;
        glfwSetWindowUserPointer(window, newV);
        glfwSetFramebufferSizeCallback(window, windowSizeCallback);
        glfwSetKeyCallback(window, keyCallback);
        glfwSetMouseButtonCallback(window, mouseButtonCallback);
        glfwSetCursorPosCallback(window, mousePosCallback);
        glfwSetScrollCallback(window, scrollCallback);
        glfwSetWindowFocusCallback(window, windowFocusCallback);
        glfwSetWindowIconifyCallback(window, windowMinimizedCallback);
        glfwSetWindowCloseCallback(window, windowCloseCallback);
        glfwShowWindow(window);
        WindowValue::GLFWinstances++;
        if(!mainWindowH) mainWindowH = newV;
        return pWindow(newV);
    }

    Window::~Window(){
        if(p == (void*)mainWindowH){
            mainWindowH = nullptr;
        }
        destroy();
    }

    void Window::destroy(){
        if(!p) return;
        auto v = (WindowValue*)p;
        if(v == mainWindowH) {
            LOGWITH("Invalid access");
            return;
        }
        // WSI trigger: assert destroyed earlier
        glfwDestroyWindow(v->handle);
        delete v;
        if(--WindowValue::GLFWinstances == 0u){
            glfwTerminate();
        }
        p = nullptr;
    }

    bool Window::isValid() const {
        return p != nullptr;
    }

    Window& Window::getMainWindow(){
        static_assert(sizeof(Window) == sizeof(void*));
        return *reinterpret_cast<Window*>(&mainWindowH);
    }

#define WV reinterpret_cast<WindowValue*>(p)
    bool Window::pollEvents(){
        if(!p) return true;
        if(WV->closed){
            return true;
        }
        glfwPollEvents();
        if(WV->closed){
            return true;
        }
        return false;
    }

    void Window::close(){
        if(!p){
            LOGWITH("Invalid access");
            return;
        }
        WV->closed = true;
    }

#if defined(YR_USE_GL3)
    void Window::setMainThread(){
        if(!p) return;
        if(glfwGetCurrentContext() != WV->handle) glfwMakeContextCurrent(WV->handle);
    }

    void Window::glRefreshInterval(int count){
        glfwSwapInterval(count);
    }

    bool Window::glPresent(){
        if(!p) return true;
        glfwSwapBuffers(WV->handle);
        return true;
    }
#endif

    // ---- 내부 헤더(yr_gui_internal.h) ------------------------------------------
    // windows 의 HWND(D3D 전용)를 얻으려고 네이티브 헤더를 엽니다. <windows.h> 를 끌고 오므로
    // 매크로가 위쪽 코드에 닿지 않게 파일 끝에 둡니다. linux 는 GLFW 창 포인터만 넘기면 됩니다.
}

#if defined(YR_PLATFORM_WINDOWS)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   define GLFW_EXPOSE_NATIVE_WIN32
#   include "../../externals/glfw/include/GLFW/glfw3native.h"
#endif

namespace yr {
    detail::NativeHandle detail::nativeHandle(const Window& w){
        NativeHandle h{};
        auto v = reinterpret_cast<WindowValue*>(WindowInternal::value(w));
        if(!v || !v->handle) return h;
        h.glfwWindow = v->handle;
        h.surfaceGeneration = 1;   // PC 는 창이 사는 동안 표면이 바뀌지 않습니다
#if defined(YR_PLATFORM_WINDOWS)
        h.hwnd = glfwGetWin32Window(v->handle);
#endif
        return h;
    }

    detail::WindowGfx* detail::windowGfx(const Window& w){
        auto v = reinterpret_cast<WindowValue*>(WindowInternal::value(w));
        return v ? &v->gfx : nullptr;
    }
}
