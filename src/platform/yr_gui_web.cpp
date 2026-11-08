#include "yr_gui.h"
#include "yr_gui_internal.h"
#include "../core/yr_log.h"

#include <emscripten.h>
#include <emscripten/html5.h>
#include <cstring>
#include <memory>
#include <vector>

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
        bool closed = false;
        GUIConfig config{};
        detail::WindowGfx gfx{};
        std::unique_ptr<detail::InputState> input;   // 창과 함께 만들고 지움(TicketVector 가 이동 불가라 gui 초기화를 위해 포인터로)
#if defined(YR_USE_WEBGL)
        EMSCRIPTEN_WEBGL_CONTEXT_HANDLE glContext{}; // 캔버스의 WebGL2 컨텍스트. 창과 함께 만들고 지웁니다
#endif
        Window* instance{};
    }gui{};

    static void unregisterCallbacks();

    /// 브라우저 입력 이벤트는 프레임 사이에 바로 오므로 쌓아 두었다가 pollEvents 에서 넣습니다.
    /// 바로 넣으면 이미 지난 프레임 번호로 찍혀 다음 프레임에 '이번 프레임 입력'으로 보이지 않습니다.
    struct WebInput {
        enum class Type : uint8_t { KEY, BUTTON, CURSOR, SCROLL, TOUCH, RELEASE_ALL };
        Type type;
        bool down = false;
        detail::TouchAction touch = detail::TouchAction::DOWN;
        uint16_t code = 0;      // Key 또는 MouseButton
        int64_t id = 0;         // 터치 identifier
        vec2 v;
    };
    static std::vector<WebInput> pendingInput;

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

    bool Window::isHidden() const {
        return isValid() && gui.minimized;
    }

    bool Window::isFocused() const {
        return isValid() && gui.active;
    }

    static void windowSizeCallback(int w, int h){
        gui.width = w;
        gui.height = h;
        // 창 크기 = 프레임버퍼 크기 정책. 캔버스 drawing buffer 를 이 값에 맞춥니다.
        emscripten_set_canvas_element_size(gui.canvas, w, h);
    }

    static void windowCloseCallback(){
        gui.closed = true;
    }

    static void windowMinimizedCallback(int minimized){
        gui.minimized = (bool)minimized;
        LOGWITH(minimized);
    }

    static void windowFocusCallback(int focused){
        gui.active = (bool)focused;
        LOGWITH(focused);
    }

    // --- 브라우저 이벤트 -> 위 콜백들 ---
    // 모바일의 onAppCmd 가 하던 분배를 웹은 브라우저가 직접 해 줍니다.

    /// lo <= v <= hi 를 비교 하나로. 부호 없는 뺄셈이라 v 가 lo 보다 작으면 큰 수가 되어 걸러집니다. lo <= hi 여야 합니다.
    static inline bool inRange(int v, int lo, int hi){
        return unsigned(v) - unsigned(lo) <= unsigned(hi) - unsigned(lo);
    }

    /// KeyboardEvent.code(물리 키 위치) → 공통 키. 모르는 키는 Key::COUNT.
    /// keyCode/which 는 0 으로 오는 경우가 있어 쓰지 않습니다.
    static Key mapCode(const char* c){
        auto digit = [](char ch){ return inRange(ch, '0', '9'); };
        if(!std::strncmp(c, "Key", 3) && inRange(c[3], 'A', 'Z') && !c[4]) return Key(int(Key::A) + (c[3] - 'A'));
        if(!std::strncmp(c, "Digit", 5) && digit(c[5]) && !c[6]) return Key(int(Key::D0) + (c[5] - '0'));
        if(!std::strncmp(c, "Numpad", 6) && digit(c[6]) && !c[7]) return Key(int(Key::NUMPAD_0) + (c[6] - '0'));
        if(c[0] == 'F' && digit(c[1]) && (!c[2] || (digit(c[2]) && !c[3]))){
            int n = c[1] - '0';
            if(c[2]) n = n * 10 + (c[2] - '0');
            if(inRange(n, 1, 24)) return Key(int(Key::F1) + (n - 1));
            return Key::COUNT;
        }
        static const struct { const char* code; Key key; } TABLE[] = {
            { "Space", Key::SPACE }, { "Quote", Key::APOSTROPHE }, { "Comma", Key::COMMA }, { "Minus", Key::MINUS },
            { "Period", Key::PERIOD }, { "Slash", Key::SLASH }, { "Semicolon", Key::SEMICOLON }, { "Equal", Key::EQUAL },
            { "BracketLeft", Key::LEFT_BRACKET }, { "Backslash", Key::BACKSLASH }, { "BracketRight", Key::RIGHT_BRACKET },
            { "Backquote", Key::GRAVE }, { "Escape", Key::ESCAPE }, { "Enter", Key::ENTER }, { "Tab", Key::TAB },
            { "Backspace", Key::BACKSPACE }, { "Insert", Key::INSERT }, { "Delete", Key::DEL },
            { "ArrowRight", Key::RIGHT }, { "ArrowLeft", Key::LEFT }, { "ArrowDown", Key::DOWN }, { "ArrowUp", Key::UP },
            { "PageUp", Key::PAGE_UP }, { "PageDown", Key::PAGE_DOWN }, { "Home", Key::HOME }, { "End", Key::END },
            { "CapsLock", Key::CAPS_LOCK }, { "ScrollLock", Key::SCROLL_LOCK }, { "NumLock", Key::NUM_LOCK },
            { "PrintScreen", Key::PRINT_SCREEN }, { "Pause", Key::PAUSE }, { "ContextMenu", Key::MENU },
            { "NumpadDecimal", Key::NUMPAD_DECIMAL }, { "NumpadDivide", Key::NUMPAD_DIVIDE },
            { "NumpadMultiply", Key::NUMPAD_MULTIPLY }, { "NumpadSubtract", Key::NUMPAD_SUBTRACT },
            { "NumpadAdd", Key::NUMPAD_ADD }, { "NumpadEnter", Key::NUMPAD_ENTER }, { "NumpadEqual", Key::NUMPAD_EQUAL },
            { "ShiftLeft", Key::LEFT_SHIFT }, { "ControlLeft", Key::LEFT_CONTROL }, { "AltLeft", Key::LEFT_ALT },
            { "MetaLeft", Key::LEFT_SUPER }, { "OSLeft", Key::LEFT_SUPER },
            { "ShiftRight", Key::RIGHT_SHIFT }, { "ControlRight", Key::RIGHT_CONTROL }, { "AltRight", Key::RIGHT_ALT },
            { "MetaRight", Key::RIGHT_SUPER }, { "OSRight", Key::RIGHT_SUPER },
            { "BrowserBack", Key::BACK },
        };
        for(const auto& t : TABLE){
            if(!std::strcmp(c, t.code)) return t.key;
        }
        return Key::COUNT;
    }

    static EM_BOOL onKey(int type, const EmscriptenKeyboardEvent* e, void*){
        if(e->repeat) return EM_TRUE;
        const Key k = mapCode(e->code);
        if(k != Key::COUNT){
            WebInput& in = pendingInput.emplace_back(WebInput{ WebInput::Type::KEY });
            in.code = uint16_t(k);
            in.down = type == EMSCRIPTEN_EVENT_KEYDOWN;
        }
        return EM_TRUE; // 브라우저 기본 동작(스크롤 등) 차단
    }

    static EM_BOOL onMouseButton(int type, const EmscriptenMouseEvent* e, void*){
        // MouseEvent.button: 0 왼쪽, 1 가운데, 2 오른쪽, 3 뒤로, 4 앞으로
        static const MouseButton MAP[] = { MouseButton::LEFT, MouseButton::MIDDLE, MouseButton::RIGHT, MouseButton::BACK, MouseButton::FORWARD };
        if(type == EMSCRIPTEN_EVENT_MOUSEDOWN){
            // 움직임 없이 누르는 경우도 있어 누른 자리를 커서로도 넣습니다. 떼기는 창 전체에서 받으므로
            // 좌표가 캔버스 기준이 아니라 넣지 않습니다.
            pendingInput.emplace_back(WebInput{ WebInput::Type::CURSOR }).v = vec2{ float(e->targetX), float(e->targetY) };
        }
        if(e->button < 5){
            WebInput& in = pendingInput.emplace_back(WebInput{ WebInput::Type::BUTTON });
            in.code = uint16_t(MAP[e->button]);
            in.down = type == EMSCRIPTEN_EVENT_MOUSEDOWN;
        }
        return EM_TRUE;
    }

    static EM_BOOL onMousePos(int, const EmscriptenMouseEvent* e, void*){
        // 캔버스 CSS 픽셀 = drawing buffer 픽셀(창 좌표 정책)
        pendingInput.emplace_back(WebInput{ WebInput::Type::CURSOR }).v = vec2{ float(e->targetX), float(e->targetY) };
        return EM_TRUE;
    }

    static EM_BOOL onWheel(int, const EmscriptenWheelEvent* e, void*){
        // 공통 단위는 휠 눈금. 한 눈금이 대개 픽셀 모드 100px(Chromium), 줄 모드 3줄(Firefox)이라 그 값으로 나눕니다(근사).
        // y 는 위(멀어지는 쪽)가 + 이므로 deltaY(아래가 +)를 뒤집습니다.
        double scale = 1.0;
        if(e->deltaMode == DOM_DELTA_PIXEL) scale = 1.0 / 100.0;
        else if(e->deltaMode == DOM_DELTA_LINE) scale = 1.0 / 3.0;
        pendingInput.emplace_back(WebInput{ WebInput::Type::SCROLL }).v = vec2{ float(e->deltaX * scale), float(-e->deltaY * scale) };
        return EM_TRUE;
    }

    static EM_BOOL onTouch(int type, const EmscriptenTouchEvent* e, void*){
        detail::TouchAction action = detail::TouchAction::MOVE;
        if(type == EMSCRIPTEN_EVENT_TOUCHSTART) action = detail::TouchAction::DOWN;
        else if(type == EMSCRIPTEN_EVENT_TOUCHEND || type == EMSCRIPTEN_EVENT_TOUCHCANCEL) action = detail::TouchAction::UP;
        for(int i = 0; i < e->numTouches; ++i){
            const EmscriptenTouchPoint& t = e->touches[i];
            if(!t.isChanged) continue;
            WebInput& in = pendingInput.emplace_back(WebInput{ WebInput::Type::TOUCH });
            in.touch = action;
            in.id = t.identifier;
            in.v = vec2{ float(t.targetX), float(t.targetY) };
        }
        return EM_TRUE;
    }

    static EM_BOOL onFocusChange(int type, const EmscriptenFocusEvent*, void*){
        const bool focused = type == EMSCRIPTEN_EVENT_FOCUS;
        windowFocusCallback(focused);
        // 포커스를 잃으면 브라우저는 눌려 있던 키의 keyup 을 보내지 않습니다.
        if(!focused) pendingInput.emplace_back(WebInput{ WebInput::Type::RELEASE_ALL });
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
        // 떼기는 창 전체에서 받습니다. 캔버스 밖에서 떼면 캔버스에는 오지 않아 눌린 채로 남습니다.
        emscripten_set_mouseup_callback(w, nullptr, EM_TRUE, onMouseButton);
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
        emscripten_set_mouseup_callback(w, nullptr, EM_TRUE, nullptr);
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
        gui.input = std::make_unique<detail::InputState>();

        // resizable / decorated / hidden 은 웹에서 의미가 없습니다(캔버스는 늘 보임).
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
        gui.active = EM_ASM_INT({ return document.hasFocus() ? 1 : 0; }) != 0;

        registerCallbacks();
        detail::notifyResize(*gui.input, gui.width, gui.height);   // 첫 크기는 기록만

        gui.instance = new Window;
        gui.instance->p = gui.instance;
        return pWindow(gui.instance);
    }

    // 웹은 펌프할 큐가 없습니다. 브라우저가 콜백을 직접 부르고, 이 함수는 Context::boot 이 등록한
    // 프레임 콜백 안에서 한 번 불려 쌓인 입력을 넣고 종료 여부를 답합니다.
    bool Window::pollEvents(){
        if(!isValid()) return true;
        if(gui.closed){
            return true;
        }
        detail::beginInputFrame();
        for(const WebInput& in : pendingInput){
            switch(in.type){
                case WebInput::Type::KEY: detail::inputKey(*gui.input, Key(in.code), in.down); break;
                case WebInput::Type::BUTTON: detail::inputMouseButton(*gui.input, MouseButton(in.code), in.down); break;
                case WebInput::Type::CURSOR: detail::inputCursor(*gui.input, in.v); break;
                case WebInput::Type::SCROLL: detail::inputScroll(*gui.input, in.v); break;
                case WebInput::Type::TOUCH: detail::inputTouch(*gui.input, in.id, in.touch, in.v); break;
                case WebInput::Type::RELEASE_ALL: detail::inputReleaseAll(*gui.input); break;
            }
        }
        pendingInput.clear();
        detail::notifyResize(*gui.input, gui.width, gui.height);   // 크기는 onResize 가 바로 바꿔 둠. 콜백은 여기서
        return false;
    }

    // ---- 내부 헤더(yr_gui_internal.h) ------------------------------------------
    detail::NativeHandle detail::nativeHandle(const Window& w){
        NativeHandle h{};
        if(!w.isValid()) return h;
        h.canvas = gui.canvas;
        h.width = gui.width;     // 캔버스 drawing buffer 크기(windowSizeCallback 이 맞춰 둠)
        h.height = gui.height;
        h.surfaceGeneration = 1;   // 캔버스는 창이 사는 동안 그대로입니다
        return h;
    }

    detail::WindowGfx* detail::windowGfx(const Window& w){
        return w.isValid() ? &gui.gfx : nullptr;
    }

    detail::InputState* detail::inputState(const Window& w){
        return w.isValid() ? gui.input.get() : nullptr;
    }
}
