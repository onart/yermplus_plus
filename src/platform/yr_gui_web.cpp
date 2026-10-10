#include "yr_gui.h"
#include "yr_gui_internal.h"
#include "../core/yr_log.h"

#include <emscripten.h>
#include <emscripten/html5.h>

// Web (emscripten) 구현. CMake 가 이 파일만 고르므로, 다른 플랫폼으로 새어 들어오면
// 링크 단계가 아니라 여기서 바로 걸립니다.
#if !(defined(YR_PLATFORM_WEB))
#   error "yr_gui_web.cpp 은 Web (emscripten) 전용입니다. src/gui/sources.cmake 의 플랫폼 선택을 확인하십시오."
#endif

namespace yr {
    // 모바일의 android_app 자리. 웹은 캔버스 선택자 하나면 됩니다.
    static const char* const YR_CANVAS = "#canvas";

    static struct {
        const char* canvas{};
        int width, height;
        bool active = false;     // =document.hasFocus
        bool minimized = false;  // =document.hidden
        bool WSItrigger = false; // 이후 graphics 객체를 알고 있는 WSI 객체(내 플래그)로 대체 예정
        bool closed = false;
        GUIConfig config{};
        detail::WindowGfx gfx{};
#if defined(YR_USE_WEBGL)
        EMSCRIPTEN_WEBGL_CONTEXT_HANDLE glContext{}; // 캔버스의 WebGL2 컨텍스트. 창과 함께 만들고 지웁니다
#endif
        Window* instance{};
    }gui{};

    static void unregisterCallbacks();

    void Window::configure(const GUIConfig& cfg){
        if(gui.instance){
            LOGWITH("GUI config can be set only when there are no windows");
            return;
        }
        gui.config = cfg;
    }

    void Window::close(){
        if(!isValid()){
            LOGWITH("Invalid access");
            return;
        }
        gui.closed = true;
    }

    void Window::destroy(){
        LOGWITH("Invalid access"); // we only have main window; no destroy manually
    }

    Window::~Window(){
        if(!isValid()){
            return;
        }

        unregisterCallbacks();
#if defined(YR_USE_WEBGL)
        if(gui.glContext) emscripten_webgl_destroy_context(gui.glContext);
#endif
        Window* inst = gui.instance;
        gui.instance = nullptr;
        delete inst;
        auto cfg = gui.config;
        gui = decltype(gui){};
        gui.config = cfg;
    }

    Window& Window::getMainWindow(){
        static_assert(sizeof(Window) == sizeof(void*));
        return *gui.instance;
    }

    bool Window::isValid() const {
        return gui.instance && p == (void*)gui.instance;
    }

    static void windowSizeCallback(int w, int h){
        gui.width = w;
        gui.height = h;
        // 창 크기 = 프레임버퍼 크기 정책. 캔버스 drawing buffer 를 이 값에 맞춥니다.
        emscripten_set_canvas_element_size(gui.canvas, w, h);
        gui.WSItrigger = true;
    }

    static void windowCloseCallback(){
        gui.closed = true;
    }

    static void windowMinimizedCallback(int minimized){
        if(minimized != gui.minimized){
            gui.WSItrigger = true;
            gui.minimized = (bool)minimized;
        }
        LOGWITH(minimized);
    }

    static void windowFocusCallback(int focused){
        gui.active = (bool)focused;
        LOGWITH(focused);
    }

    // --- 브라우저 이벤트 -> 위 콜백들 ---
    // 모바일의 onAppCmd 가 하던 분배를 웹은 브라우저가 직접 해 줍니다.

    static EM_BOOL onKey(int type, const EmscriptenKeyboardEvent* e, void*){
        LOGWITH(type, e->keyCode, e->which, e->repeat);
        // TODO 키 코드 매핑. e->code (물리 키), e->key (문자)
        return EM_TRUE; // 브라우저 기본 동작(스크롤 등) 차단
    }

    static EM_BOOL onMouseButton(int type, const EmscriptenMouseEvent* e, void*){
        LOGWITH(type, (int)e->button, e->targetX, e->targetY);
        return EM_TRUE;
    }

    static EM_BOOL onMousePos(int, const EmscriptenMouseEvent* e, void*){
        LOGWITH(e->targetX, e->targetY);
        return EM_TRUE;
    }

    static EM_BOOL onWheel(int, const EmscriptenWheelEvent* e, void*){
        LOGWITH(e->deltaX, e->deltaY, (int)e->deltaMode);
        return EM_TRUE;
    }

    static EM_BOOL onTouch(int type, const EmscriptenTouchEvent* e, void*){
        LOGWITH(type, e->numTouches);
        // TODO 포인터별 좌표 분해. e->touches[i].targetX / targetY, e->touches[i].identifier
        return EM_TRUE;
    }

    static EM_BOOL onFocusChange(int type, const EmscriptenFocusEvent*, void*){
        windowFocusCallback(type == EMSCRIPTEN_EVENT_FOCUS);
        return EM_TRUE;
    }

    static EM_BOOL onVisibility(int, const EmscriptenVisibilityChangeEvent* e, void*){
        // 탭 전환/최소화. 모바일의 APP_CMD_TERM_WINDOW 자리입니다.
        windowMinimizedCallback(e->hidden);
        return EM_TRUE;
    }

    static EM_BOOL onResize(int, const EmscriptenUiEvent*, void*){
        double w = 0, h = 0;
        emscripten_get_element_css_size(gui.canvas, &w, &h);
        windowSizeCallback((int)w, (int)h);
        return EM_TRUE;
    }

    static const char* onBeforeUnload(int, const void*, void*){
        windowCloseCallback();
        return ""; // 빈 문자열 = 확인 대화상자 띄우지 않음
    }

    static void registerCallbacks(){
        const char* c = gui.canvas;
        const char* w = EMSCRIPTEN_EVENT_TARGET_WINDOW;

        emscripten_set_keydown_callback(w, nullptr, EM_TRUE, onKey);
        emscripten_set_keyup_callback(w, nullptr, EM_TRUE, onKey);

        emscripten_set_mousedown_callback(c, nullptr, EM_TRUE, onMouseButton);
        emscripten_set_mouseup_callback(c, nullptr, EM_TRUE, onMouseButton);
        emscripten_set_mousemove_callback(c, nullptr, EM_TRUE, onMousePos);
        emscripten_set_wheel_callback(c, nullptr, EM_TRUE, onWheel);

        emscripten_set_touchstart_callback(c, nullptr, EM_TRUE, onTouch);
        emscripten_set_touchend_callback(c, nullptr, EM_TRUE, onTouch);
        emscripten_set_touchmove_callback(c, nullptr, EM_TRUE, onTouch);
        emscripten_set_touchcancel_callback(c, nullptr, EM_TRUE, onTouch);

        emscripten_set_focus_callback(w, nullptr, EM_TRUE, onFocusChange);
        emscripten_set_blur_callback(w, nullptr, EM_TRUE, onFocusChange);
        emscripten_set_visibilitychange_callback(nullptr, EM_TRUE, onVisibility);
        emscripten_set_resize_callback(w, nullptr, EM_TRUE, onResize);
        emscripten_set_beforeunload_callback(nullptr, onBeforeUnload);
    }

    static void unregisterCallbacks(){
        const char* c = gui.canvas;
        const char* w = EMSCRIPTEN_EVENT_TARGET_WINDOW;

        emscripten_set_keydown_callback(w, nullptr, EM_TRUE, nullptr);
        emscripten_set_keyup_callback(w, nullptr, EM_TRUE, nullptr);

        emscripten_set_mousedown_callback(c, nullptr, EM_TRUE, nullptr);
        emscripten_set_mouseup_callback(c, nullptr, EM_TRUE, nullptr);
        emscripten_set_mousemove_callback(c, nullptr, EM_TRUE, nullptr);
        emscripten_set_wheel_callback(c, nullptr, EM_TRUE, nullptr);

        emscripten_set_touchstart_callback(c, nullptr, EM_TRUE, nullptr);
        emscripten_set_touchend_callback(c, nullptr, EM_TRUE, nullptr);
        emscripten_set_touchmove_callback(c, nullptr, EM_TRUE, nullptr);
        emscripten_set_touchcancel_callback(c, nullptr, EM_TRUE, nullptr);

        emscripten_set_focus_callback(w, nullptr, EM_TRUE, nullptr);
        emscripten_set_blur_callback(w, nullptr, EM_TRUE, nullptr);
        emscripten_set_visibilitychange_callback(nullptr, EM_TRUE, nullptr);
        emscripten_set_resize_callback(w, nullptr, EM_TRUE, nullptr);
        emscripten_set_beforeunload_callback(nullptr, nullptr);
    }

#if defined(YR_USE_WEBGL)
    static bool createGLContext(){
        EmscriptenWebGLContextAttributes attr;
        emscripten_webgl_init_context_attributes(&attr);
        attr.majorVersion = 2;
        attr.minorVersion = 0;
        attr.alpha = EM_FALSE;                 // 페이지와 합성하지 않는 불투명 캔버스
        attr.depth = EM_TRUE;
        attr.stencil = EM_TRUE;
        attr.antialias = EM_FALSE;             // 다중 표본은 필요해지면 명시적으로
        attr.preserveDrawingBuffer = EM_FALSE;
        attr.powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;
        gui.glContext = emscripten_webgl_create_context(gui.canvas, &attr);
        if(gui.glContext <= 0){
            LOGWITH("Failed to create WebGL2 context:", (int)gui.glContext);
            gui.glContext = 0;
            return false;
        }
        return true;
    }

    void Window::setMainThread(){
        if(!isValid()) return;
        if(emscripten_webgl_get_current_context() != gui.glContext) emscripten_webgl_make_context_current(gui.glContext);
    }
#endif

    pWindow::pWindow(void* p){
        handle.p = p;
    }

    pWindow Window::create(const WindowCreationOptions& options){
        // 웹은 단일 창입니다. 두 번째 이후 호출은 거부합니다.
        if(gui.instance) return pWindow(nullptr);

        gui.canvas = YR_CANVAS;

        // resizable / decorated 는 웹에서 의미가 없습니다.
        EM_ASM({ document.title = UTF8ToString($0); }, options.titleu8);

        // 창 크기 = 프레임버퍼 크기. 요청한 크기로 캔버스를 맞춥니다.
        windowSizeCallback(options.width, options.height);

#if defined(YR_USE_WEBGL)
        // GL3 에서 GLFW 가 창과 함께 컨텍스트를 만드는 것과 같은 자리입니다.
        if(!createGLContext()){
            auto cfg = gui.config;
            gui = decltype(gui){};
            gui.config = cfg;
            return pWindow(nullptr);
        }
#endif

        gui.minimized = EM_ASM_INT({ return document.hidden ? 1 : 0; }) != 0;
        gui.active = !gui.minimized;

        registerCallbacks();

        gui.instance = new Window;
        gui.instance->p = gui.instance;
        return pWindow(gui.instance);
    }

    // 웹은 펌프할 큐가 없습니다. 브라우저가 콜백을 직접 부르고, 이 함수는
    // Context::boot 이 등록한 프레임 콜백 안에서 한 번 불려 종료 여부만 답합니다.
    bool Window::pollEvents(){
        if(!isValid()) return true;
        if(gui.closed){
            return true;
        }
        return false;
    }

    // ---- 내부 헤더(yr_gui_internal.h) ------------------------------------------
    detail::NativeHandle detail::nativeHandle(const Window& w){
        NativeHandle h{};
        if(!w.isValid()) return h;
        h.canvas = gui.canvas;
        h.surfaceGeneration = 1;   // 캔버스는 창이 사는 동안 그대로입니다
        return h;
    }

    detail::WindowGfx* detail::windowGfx(const Window& w){
        return w.isValid() ? &gui.gfx : nullptr;
    }
}
