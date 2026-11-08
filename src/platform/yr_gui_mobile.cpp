#include "yr_gui.h"
#include "yr_gui_internal.h"
#include "../core/yr_log.h"
#include <game-activity/native_app_glue/android_native_app_glue.h>
#include <memory>
#if defined(YR_USE_GLES3)
#   include <EGL/egl.h>
#   include <EGL/eglext.h>
#endif

// Mobile (android) 구현. CMake 가 이 파일만 고르므로, 다른 플랫폼으로 새어 들어오면
// 링크 단계가 아니라 여기서 바로 걸립니다.
#if !(defined(YR_PLATFORM_ANDROID))
#   error "yr_gui_mobile.cpp 은 Mobile (android) 전용입니다. src/gui/sources.cmake 의 플랫폼 선택을 확인하십시오."
#endif

namespace yr {

    static struct {
        android_app* app{};
        int width, height;
        bool active = false; // =true
        bool minimized = false; // APP_CMD_STOP ~ START. 화면에서 완전히 사라진 동안
        bool closed = false;
        // 표면(ANativeWindow)이 없는 상태. TERM_WINDOW ~ INIT_WINDOW.
        // 최소화가 아니라 **표면 파괴**입니다. 프로세스와 android_main 은 살아 있고,
        // 나중에 INIT_WINDOW 로 다른 ANativeWindow 가 옵니다. 종료(APP_CMD_DESTROY)와도 별개.
        bool surfaceLost = true;
        uint32_t surfaceGeneration = 0; // 표면이 붙을 때마다 +1 (yr_gui_internal.h 참고)
        GUIConfig config{};
        detail::WindowGfx gfx{};
        std::unique_ptr<detail::InputState> input;   // 창과 함께 만들고 지움(TicketVector 가 이동 불가라 gui 초기화를 위해 포인터로)
        int32_t mouseButtons = 0;   // 마지막 마우스 buttonState(눌림·떼임을 차이로 구함)
#if defined(YR_USE_GLES3)
        // GL3 의 GLFW, WebGL 의 캔버스 컨텍스트와 같은 자리입니다. 디스플레이·설정·컨텍스트는 창과 함께,
        // 표면은 ANativeWindow 가 붙어 있는 동안만(INIT_WINDOW 에서 만들고 TERM_WINDOW 에서 버림).
        EGLDisplay eglDisplay = EGL_NO_DISPLAY;
        EGLConfig eglConfig{};
        EGLContext eglContext = EGL_NO_CONTEXT;
        EGLSurface eglSurface = EGL_NO_SURFACE;
        bool eglContextLost = false;   // 한 번 잃으면 계속. 복구는 보류(설계 03 §3)
#endif
        Window* instance{};
    }gui{};

#if defined(YR_USE_GLES3)
    static bool createEGL(){
        gui.eglDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if(gui.eglDisplay == EGL_NO_DISPLAY || !eglInitialize(gui.eglDisplay, nullptr, nullptr)){
            LOGWITH("Failed to initialize EGL display:", eglGetError());
            gui.eglDisplay = EGL_NO_DISPLAY;
            return false;
        }
        const EGLint attribs[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
            EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
            EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
            EGL_NONE
        };
        EGLint count = 0;
        if(!eglChooseConfig(gui.eglDisplay, attribs, &gui.eglConfig, 1, &count) || count == 0){
            LOGWITH("No suitable EGL config:", eglGetError());
            return false;
        }
        const EGLint ctxAttribs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
        gui.eglContext = eglCreateContext(gui.eglDisplay, gui.eglConfig, EGL_NO_CONTEXT, ctxAttribs);
        if(gui.eglContext == EGL_NO_CONTEXT){
            LOGWITH("Failed to create GLES3 context:", eglGetError());
            return false;
        }
        return true;
    }

    static void destroyEGLSurface(){
        if(gui.eglSurface == EGL_NO_SURFACE) return;
        // 현재 표면이면 먼저 떼어 냅니다. 컨텍스트도 함께 떼지만 살아 있고, 다음 setMainThread 가 다시 붙입니다.
        if(eglGetCurrentSurface(EGL_DRAW) == gui.eglSurface){
            eglMakeCurrent(gui.eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        }
        eglDestroySurface(gui.eglDisplay, gui.eglSurface);
        gui.eglSurface = EGL_NO_SURFACE;
    }

    static void createEGLSurface(ANativeWindow* w){
        destroyEGLSurface();
        if(gui.eglDisplay == EGL_NO_DISPLAY) return;
        gui.eglSurface = eglCreateWindowSurface(gui.eglDisplay, gui.eglConfig, w, nullptr);
        if(gui.eglSurface == EGL_NO_SURFACE) LOGWITH("Failed to create EGL surface:", eglGetError());
    }

    static void destroyEGL(){
        if(gui.eglDisplay == EGL_NO_DISPLAY) return;
        destroyEGLSurface();
        eglMakeCurrent(gui.eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if(gui.eglContext != EGL_NO_CONTEXT) eglDestroyContext(gui.eglDisplay, gui.eglContext);
        eglTerminate(gui.eglDisplay);
        gui.eglContext = EGL_NO_CONTEXT;
        gui.eglDisplay = EGL_NO_DISPLAY;
    }
#endif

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
        
        gui.app->onAppCmd = nullptr;
#if defined(YR_USE_GLES3)
        destroyEGL();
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

    bool Window::isHidden() const {
        // 표면이 없으면 보이지 않습니다. 대개 STOP 과 겹치지만 표면만 바뀌는 순간도 있습니다.
        return isValid() && (gui.minimized || gui.surfaceLost);
    }

    bool Window::isFocused() const {
        return isValid() && gui.active;
    }

    static void windowSizeCallback(int w, int h){
        gui.width = w;
        gui.height = h;
    }

    /// lo <= v <= hi 를 비교 하나로. 부호 없는 뺄셈이라 v 가 lo 보다 작으면 큰 수가 되어 걸러집니다. lo <= hi 여야 합니다.
    static inline bool inRange(int v, int lo, int hi){
        return unsigned(v) - unsigned(lo) <= unsigned(hi) - unsigned(lo);
    }

    /// AKEYCODE → 공통 키. 모르는 키는 Key::COUNT. android 자판에는 F13 이상이 없습니다.
    static Key mapKey(int32_t k){
        if(inRange(k, AKEYCODE_A, AKEYCODE_Z)) return Key(int(Key::A) + (k - AKEYCODE_A));
        if(inRange(k, AKEYCODE_0, AKEYCODE_9)) return Key(int(Key::D0) + (k - AKEYCODE_0));
        if(inRange(k, AKEYCODE_F1, AKEYCODE_F12)) return Key(int(Key::F1) + (k - AKEYCODE_F1));
        if(inRange(k, AKEYCODE_NUMPAD_0, AKEYCODE_NUMPAD_9)) return Key(int(Key::NUMPAD_0) + (k - AKEYCODE_NUMPAD_0));
        switch(k){
            case AKEYCODE_SPACE: return Key::SPACE;
            case AKEYCODE_APOSTROPHE: return Key::APOSTROPHE;
            case AKEYCODE_COMMA: return Key::COMMA;
            case AKEYCODE_MINUS: return Key::MINUS;
            case AKEYCODE_PERIOD: return Key::PERIOD;
            case AKEYCODE_SLASH: return Key::SLASH;
            case AKEYCODE_SEMICOLON: return Key::SEMICOLON;
            case AKEYCODE_EQUALS: return Key::EQUAL;
            case AKEYCODE_LEFT_BRACKET: return Key::LEFT_BRACKET;
            case AKEYCODE_BACKSLASH: return Key::BACKSLASH;
            case AKEYCODE_RIGHT_BRACKET: return Key::RIGHT_BRACKET;
            case AKEYCODE_GRAVE: return Key::GRAVE;
            case AKEYCODE_ESCAPE: return Key::ESCAPE;
            case AKEYCODE_ENTER: return Key::ENTER;
            case AKEYCODE_TAB: return Key::TAB;
            case AKEYCODE_DEL: return Key::BACKSPACE;          // android 의 DEL 은 백스페이스
            case AKEYCODE_FORWARD_DEL: return Key::DEL;
            case AKEYCODE_INSERT: return Key::INSERT;
            case AKEYCODE_DPAD_RIGHT: return Key::RIGHT;
            case AKEYCODE_DPAD_LEFT: return Key::LEFT;
            case AKEYCODE_DPAD_DOWN: return Key::DOWN;
            case AKEYCODE_DPAD_UP: return Key::UP;
            case AKEYCODE_PAGE_UP: return Key::PAGE_UP;
            case AKEYCODE_PAGE_DOWN: return Key::PAGE_DOWN;
            case AKEYCODE_MOVE_HOME: return Key::HOME;
            case AKEYCODE_MOVE_END: return Key::END;
            case AKEYCODE_CAPS_LOCK: return Key::CAPS_LOCK;
            case AKEYCODE_SCROLL_LOCK: return Key::SCROLL_LOCK;
            case AKEYCODE_NUM_LOCK: return Key::NUM_LOCK;
            case AKEYCODE_SYSRQ: return Key::PRINT_SCREEN;
            case AKEYCODE_BREAK: return Key::PAUSE;
            case AKEYCODE_MENU: return Key::MENU;
            case AKEYCODE_NUMPAD_DOT: return Key::NUMPAD_DECIMAL;
            case AKEYCODE_NUMPAD_DIVIDE: return Key::NUMPAD_DIVIDE;
            case AKEYCODE_NUMPAD_MULTIPLY: return Key::NUMPAD_MULTIPLY;
            case AKEYCODE_NUMPAD_SUBTRACT: return Key::NUMPAD_SUBTRACT;
            case AKEYCODE_NUMPAD_ADD: return Key::NUMPAD_ADD;
            case AKEYCODE_NUMPAD_ENTER: return Key::NUMPAD_ENTER;
            case AKEYCODE_NUMPAD_EQUALS: return Key::NUMPAD_EQUAL;
            case AKEYCODE_SHIFT_LEFT: return Key::LEFT_SHIFT;
            case AKEYCODE_CTRL_LEFT: return Key::LEFT_CONTROL;
            case AKEYCODE_ALT_LEFT: return Key::LEFT_ALT;
            case AKEYCODE_META_LEFT: return Key::LEFT_SUPER;
            case AKEYCODE_SHIFT_RIGHT: return Key::RIGHT_SHIFT;
            case AKEYCODE_CTRL_RIGHT: return Key::RIGHT_CONTROL;
            case AKEYCODE_ALT_RIGHT: return Key::RIGHT_ALT;
            case AKEYCODE_META_RIGHT: return Key::RIGHT_SUPER;
            case AKEYCODE_BACK: return Key::BACK;
            default: return Key::COUNT;
        }
    }

    static void keyCallback(const GameActivityKeyEvent* e){
        if(e->repeatCount > 0) return;
        if(e->action != AKEY_EVENT_ACTION_DOWN && e->action != AKEY_EVENT_ACTION_UP) return;
        detail::inputKey(*gui.input, mapKey(e->keyCode), e->action == AKEY_EVENT_ACTION_DOWN);
    }

    static vec2 pointerPos(const GameActivityPointerAxes& p){
        return vec2{ GameActivityPointerAxes_getX(&p), GameActivityPointerAxes_getY(&p) };
    }

    static void mouseButtons(int32_t state){
        // buttonState 비트 순서대로 공통 버튼
        static const struct { int32_t bit; MouseButton button; } MAP[] = {
            { AMOTION_EVENT_BUTTON_PRIMARY, MouseButton::LEFT }, { AMOTION_EVENT_BUTTON_SECONDARY, MouseButton::RIGHT },
            { AMOTION_EVENT_BUTTON_TERTIARY, MouseButton::MIDDLE }, { AMOTION_EVENT_BUTTON_BACK, MouseButton::BACK },
            { AMOTION_EVENT_BUTTON_FORWARD, MouseButton::FORWARD },
        };
        const int32_t changed = state ^ gui.mouseButtons;
        for(const auto& m : MAP){
            if(changed & m.bit) detail::inputMouseButton(*gui.input, m.button, (state & m.bit) != 0);
        }
        gui.mouseButtons = state;
    }

    static void motionCallback(const GameActivityMotionEvent* e){
        const int action = e->action & AMOTION_EVENT_ACTION_MASK;
        const int index = (e->action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK)
                          >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
        if(e->pointerCount <= 0) return;
        if((e->source & AINPUT_SOURCE_TOUCHSCREEN) == AINPUT_SOURCE_TOUCHSCREEN){
            // 포인터별로 나눕니다. DOWN/UP 은 첫·마지막 포인터, POINTER_DOWN/UP 은 index 의 포인터 하나.
            switch(action){
                case AMOTION_EVENT_ACTION_DOWN:
                case AMOTION_EVENT_ACTION_POINTER_DOWN:
                    detail::inputTouch(*gui.input, e->pointers[index].id, detail::TouchAction::DOWN, pointerPos(e->pointers[index]));
                    break;
                case AMOTION_EVENT_ACTION_UP:
                case AMOTION_EVENT_ACTION_POINTER_UP:
                    detail::inputTouch(*gui.input, e->pointers[index].id, detail::TouchAction::UP, pointerPos(e->pointers[index]));
                    break;
                case AMOTION_EVENT_ACTION_MOVE:
                    for(int32_t i = 0; i < e->pointerCount; ++i){
                        detail::inputTouch(*gui.input, e->pointers[i].id, detail::TouchAction::MOVE, pointerPos(e->pointers[i]));
                    }
                    break;
                case AMOTION_EVENT_ACTION_CANCEL:
                    for(int32_t i = 0; i < e->pointerCount; ++i){
                        detail::inputTouch(*gui.input, e->pointers[i].id, detail::TouchAction::UP, pointerPos(e->pointers[i]));
                    }
                    break;
                default: break;
            }
        }
        else if((e->source & AINPUT_SOURCE_MOUSE) == AINPUT_SOURCE_MOUSE){
            detail::inputCursor(*gui.input, pointerPos(e->pointers[0]));
            if(action == AMOTION_EVENT_ACTION_SCROLL){
                // VSCROLL 은 위가 +, HSCROLL 은 오른쪽이 + 로 공통 규약과 같습니다.
                const float x = GameActivityPointerAxes_getAxisValue(&e->pointers[0], AMOTION_EVENT_AXIS_HSCROLL);
                const float y = GameActivityPointerAxes_getAxisValue(&e->pointers[0], AMOTION_EVENT_AXIS_VSCROLL);
                detail::inputScroll(*gui.input, vec2{ x, y });
            }
            // 실제 마우스는 buttonState 를 채우지만, 주입된 입력(adb input mouse 등)은 버튼 비트 없이
            // DOWN/UP 만 옵니다. 그때는 주 버튼으로 봅니다.
            int32_t state = e->buttonState;
            if(action == AMOTION_EVENT_ACTION_DOWN && state == 0) state = AMOTION_EVENT_BUTTON_PRIMARY;
            else if(action == AMOTION_EVENT_ACTION_MOVE && state == 0) state = gui.mouseButtons;   // 끄는 중
            mouseButtons(state);
        }
    }

    static void windowCloseCallback(){
        gui.closed = true;
    }

    /// 새 표면이 붙음. 이전 표면과 주소가 같을 수 있으므로 세대로 구분합니다.
    static void surfaceAttachedCallback(ANativeWindow* w){
        gui.surfaceLost = false;
        ++gui.surfaceGeneration;
#if defined(YR_USE_GLES3)
        createEGLSurface(w);
#endif
        windowSizeCallback(ANativeWindow_getWidth(w), ANativeWindow_getHeight(w));
        LOGWITH("surface attached, generation", gui.surfaceGeneration);
    }

    /// 표면이 사라짐. 그래픽스 쪽 정리는 여기서 하지 않습니다 - 지연 정리가 정상 경로입니다.
    /// 동기 정리(vkDeviceWaitIdle 등)는 이 콜백을 부르는 Java 메인 스레드를 잡아 ANR 위험이
    /// 있고, 표면 객체는 참조가 잡혀 있어 살아 있으며 이후 present 가 실패로 알려 줍니다.
    /// 단 GLES3 의 EGLSurface 는 여기서 바로 버립니다. GPU 를 기다리는 일이 아니라 짧고,
    /// 콜백이 돌아간 뒤로는 창을 쓰지 말라는 것이 android 의 요구이기 때문입니다.
    static void surfaceLostCallback(){
        gui.surfaceLost = true;
#if defined(YR_USE_GLES3)
        destroyEGLSurface();
#endif
        LOGWITH("surface lost, generation", gui.surfaceGeneration);
    }

    static void windowMinimizedCallback(int minimized){
        gui.minimized = (bool)minimized;
        LOGWITH(minimized);
    }

    static void windowFocusCallback(int focused){
        gui.active = (bool)focused;
        LOGWITH(focused);
        // 초점을 잃은 뒤로는 떼기가 오지 않을 수 있습니다.
        if(!focused){
            detail::inputReleaseAll(*gui.input);
            gui.mouseButtons = 0;
        }
    }

    static void onAppCmd(android_app* p, int32_t cmd){
        switch(cmd){
            case APP_CMD_INIT_WINDOW:
                if(p->window) surfaceAttachedCallback(p->window);
                break;
            case APP_CMD_TERM_WINDOW:
                // 이 콜백 안에서는 p->window 가 아직 살아 있고, 반환하면 glue 가 nullptr 로 만듭니다.
                surfaceLostCallback();
                break;
            case APP_CMD_WINDOW_RESIZED:
            case APP_CMD_CONFIG_CHANGED:
                if(p->window){
                    windowSizeCallback(ANativeWindow_getWidth(p->window),
                                          ANativeWindow_getHeight(p->window));
                }
                break;
            case APP_CMD_GAINED_FOCUS: windowFocusCallback(1); break;
            case APP_CMD_LOST_FOCUS:   windowFocusCallback(0); break;
            case APP_CMD_DESTROY:      windowCloseCallback();    break;
            // 화면에서 완전히 사라짐/다시 보임. PC 최소화·웹 탭 숨김과 같은 자리입니다.
            case APP_CMD_STOP:         windowMinimizedCallback(1); break;
            case APP_CMD_START:        windowMinimizedCallback(0); break;
            // 아래는 응용단에 알리는 길(3단계의 이벤트 전달)이 생기면 연결합니다. 지금은 로그만.
            // PAUSE/RESUME 은 초점(GAINED/LOST_FOCUS)과 거의 겹칩니다(멀티 윈도우에서 보이지만 앞이 아닐 때 차이).
            // SAVE_STATE 는 곧 프로세스가 죽을 수 있으니 저장하라는 신호입니다(glue 의 savedState 로 넘김).
            case APP_CMD_PAUSE:        LOGWITH("pause");      break;
            case APP_CMD_RESUME:       LOGWITH("resume");     break;
            case APP_CMD_SAVE_STATE:   LOGWITH("save state"); break;
            case APP_CMD_LOW_MEMORY:   LOGWITH("low memory"); break;
            default: break;
        }
    }

    pWindow::pWindow(void* p){
        handle.p = p;
    }

    pWindow Window::create(const WindowCreationOptions& options){
        if(!gui.app){
            LOGWITH("android_app not set");
            return pWindow(nullptr);
        }
        
        if(gui.instance) return pWindow(nullptr);
        // hidden 은 android 에서 의미가 없습니다(창은 액티비티의 표면이라 늘 보임).
        gui.input = std::make_unique<detail::InputState>();
#if defined(YR_USE_GLES3)
        if(!createEGL()){
            destroyEGL();
            return pWindow(nullptr);
        }
#endif
        gui.app->onAppCmd = onAppCmd;
        android_app_set_motion_event_filter(gui.app, nullptr); // 터치 외 입력 받음
        // 마우스 휠 축은 기본으로 꺼져 있습니다(X, Y 만 켜져 있음).
        GameActivityPointerAxes_enableAxis(AMOTION_EVENT_AXIS_VSCROLL);
        GameActivityPointerAxes_enableAxis(AMOTION_EVENT_AXIS_HSCROLL);

        if(gui.app->window){
            // 창보다 표면이 먼저 와 있던 경우. INIT_WINDOW 는 이미 지나갔으므로 여기서 붙입니다.
            surfaceAttachedCallback(gui.app->window);
        }
        else{
            gui.width = 0;
            gui.height = 0;
            gui.surfaceLost = true;
        }

        detail::notifyResize(*gui.input, gui.width, gui.height);   // 첫 크기는 기록만(표면이 없으면 0)

        gui.instance = new Window;
        gui.instance->p = gui.instance;
        return pWindow(gui.instance);
    }

    /// 크기 콜백. 표면이 없는 동안(TERM_WINDOW ~ INIT_WINDOW)은 크기를 모르므로 알리지 않습니다.
    static void notifyResizeIfAny(){
        if(!gui.surfaceLost) detail::notifyResize(*gui.input, gui.width, gui.height);
    }

    bool Window::pollEvents(){
        if(!isValid()) return true;
        if(gui.closed){
            return true;
        }

        detail::beginInputFrame();   // onAppCmd(초점 잃음의 떼기)도 이번 프레임 것
        int events;
        android_poll_source* source;
        while(ALooper_pollOnce(0, nullptr, &events, (void**)&source) >= 0){
            if(source) source->process(gui.app, source);
            if(gui.app->destroyRequested) break;
        }

        if(android_input_buffer* ib = android_app_swap_input_buffers(gui.app)){
            for(uint64_t i = 0; i < ib->keyEventsCount; i++){
                keyCallback(&ib->keyEvents[i]);
            }
            if(ib->keyEventsCount) android_app_clear_key_events(ib);

            for(uint64_t i = 0; i < ib->motionEventsCount; i++){
                motionCallback(&ib->motionEvents[i]);
            }
            if(ib->motionEventsCount) android_app_clear_motion_events(ib);
        }

        notifyResizeIfAny();
        if(gui.app->destroyRequested) gui.closed = true;
        if(gui.closed){
            return true;
        }
        return false;
    }

#if defined(YR_USE_GLES3)
    void Window::setMainThread(){
        if(!isValid() || gui.eglContextLost || gui.eglContext == EGL_NO_CONTEXT) return;
        // 표면이 없는 동안(TERM_WINDOW ~ INIT_WINDOW)은 표면 없이 붙여 봅니다(EGL_KHR_surfaceless_context).
        // 지원하지 않으면 실패하고 그대로 둡니다. 그 사이의 GL 호출은 아무 일도 하지 않습니다.
        if(eglGetCurrentContext() == gui.eglContext && eglGetCurrentSurface(EGL_DRAW) == gui.eglSurface) return;
        if(!eglMakeCurrent(gui.eglDisplay, gui.eglSurface, gui.eglSurface, gui.eglContext)){
            const EGLint e = eglGetError();
            if(e == EGL_CONTEXT_LOST){
                LOGWITH("EGL context lost");
                gui.eglContextLost = true;
            }
            else if(gui.eglSurface != EGL_NO_SURFACE){
                LOGWITH("eglMakeCurrent failed:", e);
            }
        }
    }

    void Window::glRefreshInterval(int count){
        if(gui.eglDisplay != EGL_NO_DISPLAY) eglSwapInterval(gui.eglDisplay, count);
    }

    bool Window::glPresent(){
        if(!isValid() || gui.eglContextLost) return !gui.eglContextLost;
        if(gui.eglSurface == EGL_NO_SURFACE) return true;
        if(eglSwapBuffers(gui.eglDisplay, gui.eglSurface)) return true;
        const EGLint e = eglGetError();
        if(e == EGL_CONTEXT_LOST){
            LOGWITH("EGL context lost");
            gui.eglContextLost = true;
            return false;
        }
        LOGWITH("eglSwapBuffers failed:", e);   // 표면이 막 사라진 경우 등. 표면 경로가 따로 처리
        return true;
    }
#endif

    void setAndroidApp(void* app){
        if(!gui.app) gui.app = (android_app*)app;
    }

    void* detail::androidApp(){
        return gui.app;
    }

    // ---- 내부 헤더(yr_gui_internal.h) ------------------------------------------
    detail::NativeHandle detail::nativeHandle(const Window& w){
        NativeHandle h{};
        if(!w.isValid() || !gui.app) return h;
        // TERM_WINDOW 뒤로는 glue 가 app->window 를 nullptr 로 만들지만, 명시적 상태를 따릅니다.
        h.window = gui.surfaceLost ? nullptr : gui.app->window;
        if(h.window){
            h.width = ANativeWindow_getWidth(static_cast<ANativeWindow*>(h.window));
            h.height = ANativeWindow_getHeight(static_cast<ANativeWindow*>(h.window));
        }
        h.surfaceGeneration = gui.surfaceGeneration;
        return h;
    }

    detail::WindowGfx* detail::windowGfx(const Window& w){
        return w.isValid() ? &gui.gfx : nullptr;
    }

    detail::InputState* detail::inputState(const Window& w){
        return w.isValid() ? gui.input.get() : nullptr;
    }
}