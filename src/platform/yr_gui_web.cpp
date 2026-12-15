#include "yr_gui.h"
#include "yr_gui_internal.h"
#include "../core/yr_log.h"
#include "../core/yr_app.h"

#include <emscripten.h>
#include <emscripten/html5.h>
#include <cstring>
#include "../core/yr_unique_ptr.h"
#include "../core/yr_string.h"
#include "../core/yr_array.h"

// Web (emscripten) 구현. CMake 가 이 파일만 고르므로, 다른 플랫폼으로 새어 들어오면
// 링크 단계가 아니라 여기서 바로 걸립니다.
#if !(defined(YR_PLATFORM_WEB))
#   error "yr_gui_web.cpp 은 Web (emscripten) 전용입니다. src/gui/sources.cmake 의 플랫폼 선택을 확인하십시오."
#endif

EM_JS_DEPS(yr_gui_web, "$specialHTMLTargets,$FS,emscripten_resume_main_loop");

namespace yr {
    // 모바일의 android_app 자리. 웹은 캔버스 하나면 됩니다(spec-46 WS). html5·WebGL·WebGPU 가 모두 이 특수 이름을
    // specialHTMLTargets 로 찾고, Window::create 가 그 자리에 Module.canvas(셸이 넣거나 받는 페이지가 createYerm({ canvas }) 로 줌,
    // 없으면 #canvas)를 겁니다. id 에 기대지 않고, specialHTMLTargets 가 모듈 인스턴스마다 따로라 한 페이지에 둘이 서로 덮지 않습니다.
    static const char* const YR_CANVAS = "!canvas";

    static struct {
        const char* canvas{};
        int width, height;
        bool active = false;     // =document.hasFocus
        bool minimized = false;  // =document.hidden
        bool closed = false;
        GUIConfig config{};
        detail::WindowGfx gfx{};
        UniquePtr<detail::InputState> input;   // 창과 함께 만들고 지움(TicketVector 가 이동 불가라 gui 초기화를 위해 포인터로)
        bool clipboardReading = false;               // navigator.clipboard.readText 를 기다리는 중(Module.yrClip 에 결과)
        int compositionVersion = 0;                  // 마지막으로 읽은 Module.yrCompVer(조합 글이 바뀔 때마다 늚)
        float caret[4] = { -1, -1, -1, -1 };         // 마지막으로 옮긴 숨긴 입력칸 자리(setTextCaret)
        CursorShape cursor = CursorShape::ARROW;     // setCursor 가 놓은 값(캔버스 CSS cursor)
        float pxPerCss[2] = { 1, 1 };                // drawing buffer 픽셀 / 캔버스 CSS 픽셀. 셸 꼴은 늘 1, 모듈 꼴은 devicePixelRatio 근처
        bool fileOpening = false;                    // 맨 앞 열기 요청의 <input type=file> 을 띄움(Module.yrOpen 에 결과)
#if defined(YR_WEB_MODULE)
        int sizeVersion = 0;                         // 마지막으로 읽은 Module.yrSizeVer(ResizeObserver 가 늘림)
#endif
#if defined(YR_USE_WEBGL)
        EMSCRIPTEN_WEBGL_CONTEXT_HANDLE glContext{}; // 캔버스의 WebGL2 컨텍스트. 창과 함께 만들고 지웁니다
#endif
        Window* instance{};
    }gui{};

    static void unregisterCallbacks();

    /// 브라우저 입력 이벤트는 프레임 사이에 바로 오므로 쌓아 두었다가 pollEvents 에서 넣습니다.
    /// 바로 넣으면 이미 지난 프레임 번호로 찍혀 다음 프레임에 '이번 프레임 입력'으로 보이지 않습니다.
    struct WebInput {
        enum class Type : uint8_t { KEY, TEXT, BUTTON, CURSOR, SCROLL, TOUCH, RELEASE_ALL };
        Type type;
        bool down = false;
        bool repeat = false;    // KEY: 길게 눌러 생긴 반복
        detail::TouchAction touch = detail::TouchAction::DOWN;
        uint16_t code = 0;      // Key 또는 MouseButton
        int64_t id = 0;         // 터치 identifier, TEXT 는 코드 포인트
        vec2 v;
    };
    static Array<WebInput> pendingInput;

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
        detail::wakeNextTick(WakeReason::WINDOW);   // 다음 tick 이 닫기를 처리하게(spec-49 EL)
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
        detail::wakeNextTick(WakeReason::WINDOW);
        detail::signalWindowEvents();
    }

    static void windowMinimizedCallback(int minimized){
        gui.minimized = (bool)minimized;
        LOGWITH(minimized);
        detail::wakeNextTick(WakeReason::WINDOW);
        detail::signalWindowEvents();
    }

    static void windowFocusCallback(int focused){
        gui.active = (bool)focused;
        LOGWITH(focused);
        detail::wakeNextTick(WakeReason::INPUT);
        detail::signalWindowEvents();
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

    /// 숨긴 입력칸(registerCallbacks 가 만듦)에 포커스가 있는지. 있으면 문자는 그 칸의 input 사건으로 받습니다.
    static bool textAreaFocused(){
        return EM_ASM_INT({ return Module.yrTextArea && document.activeElement === Module.yrTextArea ? 1 : 0; }) != 0;
    }

    static EM_BOOL onKey(int type, const EmscriptenKeyboardEvent* e, void*){
        const bool area = textAreaFocused();
        // 문자: 입력칸이 없을 때 keydown 의 key 가 코드 포인트 하나면 그것(반복 입력도 문자는 냄 — GLFW 의 charCallback 과 같게).
        // 단축키(ctrl·meta, AltGr 은 ctrl+alt 라 살림)와 IME 조합 중(keyCode 229)은 빼고, 'Enter' 같은 이름은
        // 여러 코드 포인트라 걸러집니다.
        if(!area && type == EMSCRIPTEN_EVENT_KEYDOWN && e->keyCode != 229 && (!(e->ctrlKey || e->metaKey) || (e->ctrlKey && e->altKey))){
            const unsigned char* s = reinterpret_cast<const unsigned char*>(e->key);
            uint32_t c = 0;
            int n = 0;
            if(s[0] < 0x80){ c = s[0]; n = 1; }
            else if((s[0] & 0xE0) == 0xC0){ c = s[0] & 0x1F; n = 2; }
            else if((s[0] & 0xF0) == 0xE0){ c = s[0] & 0x0F; n = 3; }
            else if((s[0] & 0xF8) == 0xF0){ c = s[0] & 0x07; n = 4; }
            bool ok = s[0] != 0 && n > 0;
            for(int i = 1; ok && i < n; ++i){
                ok = (s[i] & 0xC0) == 0x80;
                c = (c << 6) | (s[i] & 0x3F);
            }
            if(ok && s[n] == 0){
                pendingInput.emplaceBack(WebInput{ WebInput::Type::TEXT }).id = int64_t(c);
            }
        }
        // IME 가 처리 중인 키(keyCode 229 — 조합 중 백스페이스·Enter 등)는 키로 내지 않습니다. 조합을 고치는 것이라 입력칸의 확정 글을
        // 지우면 안 되고, 조합 중 Enter 는 확정(compositionend) 뒤에 keyCode 13 으로 한 번 더 옵니다(Chromium).
        if(area && e->keyCode == 229) return EM_FALSE;
        // 입력칸이 앞서 확정한 글을 이 키보다 먼저 넣습니다(확정 → Enter 차례가 KeyInput::textIndex 에 남게).
        for(;;){
            const int c = EM_ASM_INT({ var q = Module.yrText; return q && q.length ? q.shift() : -1; });
            if(c < 0) break;
            pendingInput.emplaceBack(WebInput{ WebInput::Type::TEXT }).id = int64_t(c);
        }
        const Key k = mapCode(e->code);
        if(k != Key::COUNT){
            WebInput& in = pendingInput.emplaceBack(WebInput{ WebInput::Type::KEY });
            in.code = uint16_t(k);
            in.down = type == EMSCRIPTEN_EVENT_KEYDOWN;
            in.repeat = e->repeat != 0 && in.down;
        }
        detail::wakeNextTick(WakeReason::INPUT);   // 잠든 대기 루프를 깨움(spec-49 EL, 늘 도는 꼴에선 원인만)
        detail::signalWindowEvents();
        // 브라우저 기본 동작(스크롤 등) 차단. 입력칸에 포커스가 있으면 글자가 칸에 들어가야 하므로 막지 않습니다.
        return area ? EM_FALSE : EM_TRUE;
    }

    static EM_BOOL onMouseButton(int type, const EmscriptenMouseEvent* e, void*){
        // MouseEvent.button: 0 왼쪽, 1 가운데, 2 오른쪽, 3 뒤로, 4 앞으로
        static const MouseButton MAP[] = { MouseButton::LEFT, MouseButton::MIDDLE, MouseButton::RIGHT, MouseButton::BACK, MouseButton::FORWARD };
        if(type == EMSCRIPTEN_EVENT_MOUSEDOWN){
            // 움직임 없이 누르는 경우도 있어 누른 자리를 커서로도 넣습니다. 떼기는 창 전체에서 받으므로
            // 좌표가 캔버스 기준이 아니라 넣지 않습니다.
            pendingInput.emplaceBack(WebInput{ WebInput::Type::CURSOR }).v = vec2{ float(e->targetX) * gui.pxPerCss[0], float(e->targetY) * gui.pxPerCss[1] };
        }
        if(e->button < 5){
            WebInput& in = pendingInput.emplaceBack(WebInput{ WebInput::Type::BUTTON });
            in.code = uint16_t(MAP[e->button]);
            in.down = type == EMSCRIPTEN_EVENT_MOUSEDOWN;
        }
        detail::wakeNextTick(WakeReason::INPUT);
        detail::signalWindowEvents();
        return EM_TRUE;
    }

    static EM_BOOL onMousePos(int, const EmscriptenMouseEvent* e, void*){
        // 이벤트는 캔버스 CSS 픽셀, 창 좌표는 drawing buffer 픽셀(창 좌표 정책)
        pendingInput.emplaceBack(WebInput{ WebInput::Type::CURSOR }).v = vec2{ float(e->targetX) * gui.pxPerCss[0], float(e->targetY) * gui.pxPerCss[1] };
        detail::wakeNextTick(WakeReason::INPUT);
        detail::signalWindowEvents();
        return EM_TRUE;
    }

    static EM_BOOL onWheel(int, const EmscriptenWheelEvent* e, void*){
        // 공통 단위는 휠 눈금. 한 눈금이 대개 픽셀 모드 100px(Chromium), 줄 모드 3줄(Firefox)이라 그 값으로 나눕니다(근사).
        // y 는 위(멀어지는 쪽)가 + 이므로 deltaY(아래가 +)를 뒤집습니다.
        double scale = 1.0;
        if(e->deltaMode == DOM_DELTA_PIXEL) scale = 1.0 / 100.0;
        else if(e->deltaMode == DOM_DELTA_LINE) scale = 1.0 / 3.0;
        pendingInput.emplaceBack(WebInput{ WebInput::Type::SCROLL }).v = vec2{ float(e->deltaX * scale), float(-e->deltaY * scale) };
        detail::wakeNextTick(WakeReason::INPUT);
        detail::signalWindowEvents();
        return EM_TRUE;
    }

    static EM_BOOL onTouch(int type, const EmscriptenTouchEvent* e, void*){
        detail::TouchAction action = detail::TouchAction::MOVE;
        if(type == EMSCRIPTEN_EVENT_TOUCHSTART) action = detail::TouchAction::DOWN;
        else if(type == EMSCRIPTEN_EVENT_TOUCHEND || type == EMSCRIPTEN_EVENT_TOUCHCANCEL) action = detail::TouchAction::UP;
        for(int i = 0; i < e->numTouches; ++i){
            const EmscriptenTouchPoint& t = e->touches[i];
            if(!t.isChanged) continue;
            WebInput& in = pendingInput.emplaceBack(WebInput{ WebInput::Type::TOUCH });
            in.touch = action;
            in.id = t.identifier;
            in.v = vec2{ float(t.targetX) * gui.pxPerCss[0], float(t.targetY) * gui.pxPerCss[1] };
        }
        detail::wakeNextTick(WakeReason::INPUT);
        detail::signalWindowEvents();
        return EM_TRUE;
    }

    static EM_BOOL onFocusChange(int type, const EmscriptenFocusEvent* e, void*){
        // 창에 단 콜백은 캡처 단계라 문서 안 요소(숨긴 입력칸)의 focus·blur 도 받습니다. 창 자신의 것만 봅니다.
        if(std::strcmp(e->nodeName, "#window") != 0) return EM_FALSE;
        const bool focused = type == EMSCRIPTEN_EVENT_FOCUS;
        windowFocusCallback(focused);
        // 포커스를 잃으면 브라우저는 눌려 있던 키의 keyup 을 보내지 않습니다.
        if(!focused) pendingInput.emplaceBack(WebInput{ WebInput::Type::RELEASE_ALL });
        return EM_TRUE;
    }

    static EM_BOOL onVisibility(int, const EmscriptenVisibilityChangeEvent* e, void*){
        // 탭 전환/최소화. 모바일의 APP_CMD_TERM_WINDOW 자리입니다.
        windowMinimizedCallback(e->hidden);
        return EM_TRUE;
    }

#if !defined(YR_WEB_MODULE)   // 모듈 꼴은 캔버스의 ResizeObserver(Window::create·pollEvents)
    static EM_BOOL onResize(int, const EmscriptenUiEvent*, void*){
        double w = 0, h = 0;
        emscripten_get_element_css_size(gui.canvas, &w, &h);
        windowSizeCallback((int)w, (int)h);
        detail::wakeNextTick(WakeReason::WINDOW);
        detail::signalWindowEvents();
        return EM_TRUE;
    }
#endif

    static const char* onBeforeUnload(int, const void*, void*){
        windowCloseCallback();
        return ""; // 빈 문자열 = 확인 대화상자 띄우지 않음
    }

    static void registerCallbacks(){
        const char* c = gui.canvas;
        // 대기 루프(spec-49 EL). 잠은 메인 루프 멈춤(emscripten_pause_main_loop) + 예정 시각의 setTimeout 입니다(detail::pauseWindowEvents).
        // Module.yrResume 은 멈춘 루프를 다시 켜고(다음 rAF 에 tick), Module.yrWake 는 JS 쪽에서 값이 왔다는 표시(Module.yrWoken —
        // 다음 tick 의 ENGINE 원인, detail::takeWebWake)를 남긴 뒤 켭니다. JS 가 값을 쌓는 자리(숨긴 입력칸·놓은 파일·클립보드·파일 고르기·
        // ResizeObserver)가 부릅니다. 늘 도는 꼴에선 멈추는 일이 없어 표시만 남습니다(읽는 쪽이 없음).
        EM_ASM({
            Module.yrSleeping = false;
            Module.yrWoken = false;
            Module.yrWakeTimer = 0;
            Module.yrResume = function() {
                if (Module.yrWakeTimer) { clearTimeout(Module.yrWakeTimer); Module.yrWakeTimer = 0; }
                if (!Module.yrSleeping) return;
                Module.yrSleeping = false;
                _emscripten_resume_main_loop();
            };
            Module.yrWake = function() { Module.yrWoken = true; Module.yrResume(); };
        });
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
#if !defined(YR_WEB_MODULE)
        emscripten_set_resize_callback(w, nullptr, EM_TRUE, onResize);   // 모듈 꼴은 캔버스의 ResizeObserver(Window::create)
#endif
        emscripten_set_beforeunload_callback(nullptr, onBeforeUnload);

        // 숨긴 입력칸. showSoftKeyboard 가 포커스를 주면 모바일 브라우저가 키보드를 띄우고, 브라우저 IME 가 조합한 글이
        // 이 칸에 들어옵니다. 조합이 끝난 글만 코드 포인트로 쌓고(pollEvents 가 꺼냄) 칸을 비웁니다. 조합 중 글은 compositionupdate 의
        // data 로 받아 Module.yrComp 에 두고 Module.yrCompVer 를 늘립니다(pollEvents 가 바뀌었을 때만 읽음). Module.yrDrop 이면
        // (cancelComposition) 다음 compositionend 의 글을 버립니다.
        EM_ASM({
            // id 는 주지 않습니다 — 한 페이지에 인스턴스가 둘이어도 저마다 Module.yrTextArea 로 자기 칸만 가리킵니다.
            var t = document.createElement('textarea');
            t.setAttribute('autocomplete', 'off');
            t.setAttribute('autocorrect', 'off');
            t.setAttribute('autocapitalize', 'off');
            t.setAttribute('spellcheck', 'false');
            t.setAttribute('aria-hidden', 'true');
            t.style.cssText = 'position:fixed;left:0;top:0;width:1px;height:1px;opacity:0;border:0;padding:0;margin:0;resize:none;pointer-events:none;';
            document.body.appendChild(t);
            Module.yrText = [];
            var take = function() {
                var s = t.value;
                t.value = "";
                for (var ch of s) Module.yrText.push(ch.codePointAt(0));
                if (s.length) if (Module.yrWake) Module.yrWake();
            };
            Module.yrComp = [];
            Module.yrCompVer = 0;
            Module.yrDrop = false;
            var setComp = function(s) {
                Module.yrComp = [];
                for (var ch of s) Module.yrComp.push(ch.codePointAt(0));
                Module.yrCompVer++;
                if (Module.yrWake) Module.yrWake();
            };
            t.addEventListener('input', function(e) { if (!e.isComposing) take(); });
            t.addEventListener('compositionupdate', function(e) { setComp(e.data || ""); });
            t.addEventListener('compositionend', function() {
                if (Module.yrComp.length) setComp("");
                if (Module.yrDrop) {
                    Module.yrDrop = false;
                    t.value = "";
                    return;
                }
                take();
            });
            Module.yrTextArea = t;
        });

        // 파일 놓기: 캔버스에 떨군 파일을 MEMFS /yr_drop/<번호>/<원래 이름> 에 쓰고 그 경로를 Module.yrDropped 에 쌓습니다(pollEvents 가 꺼냄).
        // 읽기는 비동기라 여러 파일이면 끝난 차례로 쌓입니다. 놓은 자리(캔버스 CSS px)는 Module.yrDropPos.
        EM_ASM({
            var c = specialHTMLTargets['!canvas'];
            Module.yrDropped = [];
            Module.yrDropOld = [];
            Module.yrDropN = 0;
            Module.yrDropPos = null;
            var hasFiles = function(e) { return e.dataTransfer && Array.prototype.indexOf.call(e.dataTransfer.types || [], 'Files') >= 0; };
            Module.yrDragOver = function(e) {
                if (!hasFiles(e)) return;
                e.preventDefault();
                e.dataTransfer.dropEffect = 'copy';
            };
            Module.yrDropFiles = function(e) {
                if (!hasFiles(e)) return;
                e.preventDefault();
                var r = c.getBoundingClientRect();
                Module.yrDropPos = ([e.clientX - r.left, e.clientY - r.top]);
                var fs = e.dataTransfer.files;
                for (var i = 0; i < fs.length; i++) {
                    var f = fs[i];
                    var dir = '/yr_drop/' + (Module.yrDropN++);
                    f.arrayBuffer().then(function(d, path) {
                        return function(b) {
                            try { FS.mkdir('/yr_drop'); } catch (err) {}
                            try { FS.mkdir(d); } catch (err) {}
                            FS.writeFile(path, new Uint8Array(b));
                            Module.yrDropped.push(path);
                            if (Module.yrWake) Module.yrWake();
                        };
                    }(dir, dir + '/' + f.name.replace(/[\\/]/g, '_')), function() {});
                }
            };
            c.addEventListener('dragover', Module.yrDragOver);
            c.addEventListener('drop', Module.yrDropFiles);
            Module.yrDropCanvas = c;
        });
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
#if !defined(YR_WEB_MODULE)
        emscripten_set_resize_callback(w, nullptr, EM_TRUE, nullptr);
#endif
        emscripten_set_beforeunload_callback(nullptr, nullptr);

        EM_ASM({
            if (Module.yrResize) Module.yrResize.disconnect();
            Module.yrResize = null;
            if (Module.yrTextArea) Module.yrTextArea.remove();
            Module.yrTextArea = null;
            Module.yrText = [];
            Module.yrComp = [];
            Module.yrClip = null;
            var c = Module.yrDropCanvas;
            if (c) {
                c.removeEventListener('dragover', Module.yrDragOver);
                c.removeEventListener('drop', Module.yrDropFiles);
            }
            Module.yrDropCanvas = null;
            var all = (Module.yrDropOld || []).concat(Module.yrDropped || []);
            for (var i = 0; i < all.length; i++) { try { FS.unlink(all[i]); FS.rmdir(all[i].substring(0, all[i].lastIndexOf('/'))); } catch (err) {} }
            Module.yrDropped = [];
            Module.yrDropOld = [];
            if (Module.yrOpenInput) Module.yrOpenInput.remove();
            Module.yrOpenInput = null;
            Module.yrOpen = null;
        });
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

        // 캔버스: Module.canvas(기본·최소 셸이 넣음, 모듈 꼴은 받는 페이지가 createYerm({ canvas }) 로 줌), 없으면 #canvas.
        if(!EM_ASM_INT({
            var c = Module.canvas || document.querySelector('#canvas');
            if (!c) return 0;
            specialHTMLTargets['!canvas'] = c;
            return 1;
        })){
            LOGWITH("no canvas (Module.canvas / #canvas)");
            return pWindow(nullptr);
        }
        gui.canvas = YR_CANVAS;
        gui.input = makeUnique<detail::InputState>();

        // resizable / decorated / hidden 은 웹에서 의미가 없습니다(캔버스는 늘 보임).
#if defined(YR_WEB_MODULE)
        // 모듈 꼴: 페이지는 받는 쪽 것이라 document.title 은 건드리지 않습니다.
        // 창 크기 = 프레임버퍼 크기 = 캔버스 CSS 크기 × devicePixelRatio(받는 쪽이 정한 자리를 따름). CSS 크기가 없는 캔버스(속성 크기를
        // 따라 늘어나는 것)는 요청 크기 ÷ devicePixelRatio 로 못 박습니다 — 안 그러면 buffer 를 키울 때마다 CSS 크기도 따라 커집니다.
        // 뒤의 크기 바뀜은 ResizeObserver 가 Module.yrSize 에 두고 pollEvents 가 맞춥니다.
        // (EM_ASM 은 매크로라 JS 의 괄호 밖 쉼표가 인자 구분이 됩니다 — var 를 하나씩, 배열 리터럴은 괄호 안에서만.)
        int size[4] = {};
        EM_ASM({
            var c = specialHTMLTargets['!canvas'];
            var dpr = window.devicePixelRatio || 1;
            var w0 = c.clientWidth;
            var h0 = c.clientHeight;
            c.width = c.width + 1;
            c.height = c.height + 1;
            var autoW = c.clientWidth !== w0;
            var autoH = c.clientHeight !== h0;
            c.width = c.width - 1;
            c.height = c.height - 1;
            if (autoW) c.style.width = ($0 / dpr) + 'px';
            if (autoH) c.style.height = ($1 / dpr) + 'px';
            var cw = c.clientWidth;
            var ch = c.clientHeight;
            HEAP32[($2 >> 2) + 0] = Math.round(cw * dpr);
            HEAP32[($2 >> 2) + 1] = Math.round(ch * dpr);
            HEAP32[($2 >> 2) + 2] = cw;
            HEAP32[($2 >> 2) + 3] = ch;
            Module.yrSize = null;
            Module.yrSizeVer = 0;
            Module.yrResize = new ResizeObserver(function(es) {
                var e = es[es.length - 1];
                var r = e.contentRect;
                var d = e.devicePixelContentBoxSize && e.devicePixelContentBoxSize[0];
                var r2 = window.devicePixelRatio || 1;
                Module.yrSize = [d ? d.inlineSize : Math.round(r.width * r2), d ? d.blockSize : Math.round(r.height * r2), r.width, r.height];
                Module.yrSizeVer++;
                if (Module.yrWake) Module.yrWake();
            });
            try { Module.yrResize.observe(c, { box: 'device-pixel-content-box' }); } catch (err) { Module.yrResize.observe(c); }
        }, options.width, options.height, size);
        if(size[0] <= 0 || size[1] <= 0){   // 보이지 않는 캔버스(display:none 등) — 요청 크기로 시작하고 보이면 따라감
            size[0] = options.width; size[1] = options.height;
            size[2] = 0; size[3] = 0;
        }
        gui.pxPerCss[0] = size[2] > 0 ? float(size[0]) / float(size[2]) : 1.0f;
        gui.pxPerCss[1] = size[3] > 0 ? float(size[1]) / float(size[3]) : 1.0f;
        windowSizeCallback(size[0], size[1]);
#else
        EM_ASM({ document.title = UTF8ToString($0); }, options.titleu8);

        // 창 크기 = 프레임버퍼 크기. 요청한 크기로 캔버스를 맞춥니다.
        windowSizeCallback(options.width, options.height);
#endif

#if defined(YR_USE_WEBGL)
        // GL3 에서 GLFW 가 창과 함께 컨텍스트를 만드는 것과 같은 자리입니다.
        if(!createGLContext()){
#if defined(YR_WEB_MODULE)
            EM_ASM({ if (Module.yrResize) Module.yrResize.disconnect(); Module.yrResize = null; });
#endif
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
                case WebInput::Type::KEY:
                    if(in.repeat) detail::inputKeyRepeat(*gui.input, Key(in.code));
                    else detail::inputKey(*gui.input, Key(in.code), in.down);
                    break;
                case WebInput::Type::TEXT: detail::inputText(*gui.input, char32_t(in.id)); break;
                case WebInput::Type::BUTTON: detail::inputMouseButton(*gui.input, MouseButton(in.code), in.down); break;
                case WebInput::Type::CURSOR: detail::inputCursor(*gui.input, in.v); break;
                case WebInput::Type::SCROLL: detail::inputScroll(*gui.input, in.v); break;
                case WebInput::Type::TOUCH: detail::inputTouch(*gui.input, in.id, in.touch, in.v); break;
                case WebInput::Type::RELEASE_ALL: detail::inputReleaseAll(*gui.input); break;
            }
        }
        pendingInput.clear();
        // 숨긴 입력칸에서 확정된 문자
        for(;;){
            const int c = EM_ASM_INT({ var q = Module.yrText; return q && q.length ? q.shift() : -1; });
            if(c < 0) break;
            detail::inputText(*gui.input, char32_t(c));
        }
        // 조합 중 글(바뀌었을 때만 읽음). 커서는 늘 조합 끝(브라우저가 조합 안 커서를 주지 않음).
        const int compositionVersion = EM_ASM_INT({ return Module.yrCompVer | 0; });
        if(compositionVersion != gui.compositionVersion){
            gui.compositionVersion = compositionVersion;
            const int n = EM_ASM_INT({ return Module.yrComp ? Module.yrComp.length : 0; });
            Array<char32_t> comp(size_t(n > 0 ? n : 0));
            if(n > 0) EM_ASM({ for (var i = 0; i < $1; i++) HEAPU32[($0 >> 2) + i] = Module.yrComp[i]; }, comp.data(), n);
            detail::inputComposition(*gui.input, comp.data(), comp.size(), uint32_t(comp.size()));
        }
        // 합성 입력(spec-42 IG-0). 실제 입력 뒤, 클립보드 읽기 전.
        detail::applyInjected(*gui.input);
        if(!gui.input) return true;   // 콜백이 창을 부순 경우
        // 클립보드 읽기는 비동기입니다. 요청이 있으면 한 번 시작하고, 끝난 뒤의 pollEvents 에서 그동안 쌓인 요청을 모두 채웁니다.
        if(gui.clipboardReading){
            const int len = EM_ASM_INT({
                var s = Module.yrClip;
                if (s === null || s === undefined) return -1;
                Module.yrClipBytes = new TextEncoder().encode(s);
                return Module.yrClipBytes.length;
            });
            if(len >= 0){
                String text(size_t(len), '\0');
                EM_ASM({ HEAPU8.set(Module.yrClipBytes, $0); Module.yrClipBytes = null; Module.yrClip = null; }, text.data());
                gui.clipboardReading = false;
                detail::deliverClipboard(*gui.input, text.cStr(), text.size());
                if(!gui.input) return true;   // 콜백이 창을 부순 경우(gui 는 정적이라 읽어도 됨)
            }
        }
        if(!gui.clipboardReading && !gui.input->clipboardRequests.empty()){
            gui.clipboardReading = true;
            EM_ASM({
                Module.yrClip = null;
                var done = function(s) { Module.yrClip = typeof s === 'string' ? s : ""; if (Module.yrWake) Module.yrWake(); };
                if (navigator.clipboard && navigator.clipboard.readText) navigator.clipboard.readText().then(done, function() { done(""); });
                else done("");
            });
        }
        // 떨군 파일(registerCallbacks 의 drop). 지난번에 내준 MEMFS 파일은 이번 것이 들어올 때 지웁니다(그때까지 fopen 으로 읽을 수 있음).
        const int droppedCount = EM_ASM_INT({ return Module.yrDropped ? Module.yrDropped.length : 0; });
        if(droppedCount > 0){
            float at[2] = { -1, -1 };
            EM_ASM({
                var o = Module.yrDropOld || [];
                for (var i = 0; i < o.length; i++) { try { FS.unlink(o[i]); FS.rmdir(o[i].substring(0, o[i].lastIndexOf('/'))); } catch (err) {} }
                Module.yrDropOld = Module.yrDropped;
                Module.yrDropped = [];
                if (Module.yrDropPos) { HEAPF32[($0 >> 2) + 0] = Module.yrDropPos[0]; HEAPF32[($0 >> 2) + 1] = Module.yrDropPos[1]; }
            }, at);
            if(at[0] >= 0 && at[1] >= 0) detail::inputCursor(*gui.input, vec2{ at[0] * gui.pxPerCss[0], at[1] * gui.pxPerCss[1] });
            for(int i = 0; i < droppedCount; i++){
                const int len = EM_ASM_INT({ Module.yrTmp = new TextEncoder().encode(Module.yrDropOld[$0]); return Module.yrTmp.length; }, i);
                String path(size_t(len), '\0');
                EM_ASM({ HEAPU8.set(Module.yrTmp, $0); Module.yrTmp = null; }, path.data());
                gui.input->droppedFiles.pushBack(std::move(path));
            }
        }
        // 시스템 파일 고르기. 저장은 내려받기(<a download>)를 시작하고 바로 true 로 끝냅니다(어디에 썼는지·취소는 브라우저 몫이라 알 수 없음).
        // 열기는 <input type=file> 을 띄우고 고른 파일을 읽은 뒤(Module.yrOpen) 다음 pollEvents 에서 끝냅니다. 브라우저는 사용자 조작 뒤
        // 잠깐만 고르기 창을 허락합니다(누르기 → 다음 프레임의 요청은 그 안).
        if(!gui.input->fileRequests.empty()){
            detail::InputState::FileRequest& req = gui.input->fileRequests[0];
            if(req.save){
                EM_ASM({
                    var b = new Blob([HEAPU8.slice($0, $0 + $1)], { type: UTF8ToString($3) });
                    var u = URL.createObjectURL(b);
                    var a = document.createElement('a');
                    a.href = u;
                    a.download = UTF8ToString($2);
                    a.style.display = 'none';
                    document.body.appendChild(a);
                    a.click();
                    a.remove();
                    setTimeout(function() { URL.revokeObjectURL(u); }, 60000);
                }, req.data.data(), req.data.size(), req.text.cStr(), req.mime.cStr());
                detail::deliverSaveFile(*gui.input, true);
            }
            else if(!gui.fileOpening){
                gui.fileOpening = true;
                EM_ASM({
                    var ext = UTF8ToString($0).split(';');
                    var accept = [];
                    for (var i = 0; i < ext.length; i++) { var e = ext[i].trim(); if (e) accept.push('.' + e); }
                    var inp = document.createElement('input');
                    inp.type = 'file';
                    if (accept.length) inp.accept = accept.join(',');
                    inp.style.display = 'none';
                    document.body.appendChild(inp);
                    Module.yrOpen = null;
                    Module.yrOpenInput = inp;
                    var done = function(bytes, name) {
                        if (Module.yrOpenInput !== inp) return;
                        Module.yrOpenInput = null;
                        inp.remove();
                        Module.yrOpen = ({ bytes: bytes, name: name });
                        if (Module.yrWake) Module.yrWake();
                    };
                    inp.addEventListener('change', function() {
                        var f = inp.files && inp.files[0];
                        if (!f) { done(null, ""); return; }
                        f.arrayBuffer().then(function(b) { done(new Uint8Array(b), f.name); }, function() { done(null, ""); });
                    });
                    inp.addEventListener('cancel', function() { done(null, ""); });
                    inp.click();
                }, req.text.cStr());
            }
            else{
                int sizes[2] = { -1, 0 };   // 바이트 수(-1 = 아직, -2 = 취소·실패), 이름 바이트 수
                EM_ASM({
                    var o = Module.yrOpen;
                    if (!o) return;
                    Module.yrOpenName = new TextEncoder().encode(o.name || "");
                    HEAP32[($0 >> 2) + 0] = o.bytes ? o.bytes.length : -2;
                    HEAP32[($0 >> 2) + 1] = Module.yrOpenName.length;
                }, sizes);
                if(sizes[0] != -1){
                    gui.fileOpening = false;
                    Array<uint8_t> data;
                    String name(size_t(sizes[1]), '\0');
                    if(sizes[0] >= 0) data.resize(size_t(sizes[0]));
                    EM_ASM({
                        var o = Module.yrOpen;
                        if (o.bytes && $1) HEAPU8.set(o.bytes, $0);
                        HEAPU8.set(Module.yrOpenName, $2);
                        Module.yrOpen = null;
                        Module.yrOpenName = null;
                    }, data.data(), data.size(), name.data());
                    if(sizes[0] >= 0) detail::deliverOpenFile(*gui.input, data.data(), data.size(), name.cStr());
                    else detail::deliverOpenFile(*gui.input, nullptr, 0, "");
                }
            }
        }
        if(!gui.input) return true;   // 콜백이 창을 부순 경우
#if defined(YR_WEB_MODULE)
        // 받는 쪽 캔버스 크기 바뀜(ResizeObserver). 0 크기(숨겨짐)는 넘기고 앞 크기를 둡니다.
        const int sizeVersion = EM_ASM_INT({ return Module.yrSizeVer | 0; });
        if(sizeVersion != gui.sizeVersion){
            gui.sizeVersion = sizeVersion;
            float size[4] = {};
            EM_ASM({ for (var i = 0; i < 4; i++) HEAPF32[($0 >> 2) + i] = Module.yrSize[i]; }, size);
            if(size[0] > 0 && size[1] > 0 && size[2] > 0 && size[3] > 0){
                gui.pxPerCss[0] = size[0] / size[2];
                gui.pxPerCss[1] = size[1] / size[3];
                if(int(size[0]) != gui.width || int(size[1]) != gui.height){
                    windowSizeCallback(int(size[0]), int(size[1]));
                    detail::addWakeReason(WakeReason::WINDOW);   // 이번 tick 은 반드시 한 장(spec-49 EL)
                }
            }
        }
#endif
        detail::notifyResize(*gui.input, gui.width, gui.height);   // 크기는 onResize(모듈 꼴은 위)가 바꿔 둠. 콜백은 여기서
        return false;
    }

    void Window::setClipboardText(const char* textu8){
        if(!isValid() || !textu8) return;
        EM_ASM({
            var s = UTF8ToString($0);
            if (navigator.clipboard && navigator.clipboard.writeText) navigator.clipboard.writeText(s).catch(function() {});
        }, textu8);
    }

    void Window::showSoftKeyboard(){
        if(!isValid()) return;
        EM_ASM({ if (Module.yrTextArea) Module.yrTextArea.focus({ preventScroll: true }); });
    }

    void Window::hideSoftKeyboard(){
        if(!isValid()) return;
        EM_ASM({ if (Module.yrTextArea && document.activeElement === Module.yrTextArea) Module.yrTextArea.blur(); });
    }

    void Window::cancelComposition(){
        if(!isValid()) return;
        detail::clearComposition(*gui.input);
        // 브라우저의 조합은 입력칸에서 포커스를 빼야 끝납니다. 끝나며 오는 compositionend 의 글은 버리고, 포커스는 되돌립니다.
        EM_ASM({
            var t = Module.yrTextArea;
            if (!t || !Module.yrComp || !Module.yrComp.length) return;
            Module.yrDrop = true;
            var had = document.activeElement === t;
            t.blur();   // compositionend 가 (대개 이 안에서) 와서 yrDrop 을 내림 — 늦게 와도 그 글은 버림
            t.value = "";
            Module.yrComp = [];
            Module.yrCompVer++;
            if (had) t.focus({ preventScroll: true });
        });
        gui.compositionVersion = EM_ASM_INT({ return Module.yrCompVer | 0; });
    }

    // 숨긴 입력칸은 키를 keydown 으로 받으므로 채우지 않습니다.
    void Window::setTextContext(const char32_t*, size_t, uint32_t, uint32_t){}

    void Window::setTextCaret(vec2 pos, vec2 size){
        if(!isValid()) return;
        if(gui.caret[0] == pos.x && gui.caret[1] == pos.y && gui.caret[2] == size.x && gui.caret[3] == size.y) return;
        gui.caret[0] = pos.x; gui.caret[1] = pos.y; gui.caret[2] = size.x; gui.caret[3] = size.y;
        // 창 좌표(drawing buffer 픽셀)를 캔버스 CSS 픽셀로 바꿔 둡니다. 칸은 보이지 않지만 브라우저가 조합·후보 창을 그 자리에 둡니다.
        EM_ASM({
            var t = Module.yrTextArea;
            var c = specialHTMLTargets['!canvas'];
            if (!t || !c) return;
            var r = c.getBoundingClientRect();
            t.style.left = (r.left + $0) + 'px';
            t.style.top = (r.top + $1) + 'px';
            t.style.height = Math.max(1, $3) + 'px';
        }, pos.x / gui.pxPerCss[0], pos.y / gui.pxPerCss[1], size.x / gui.pxPerCss[0], size.y / gui.pxPerCss[1]);
    }

    // ---- 창 꼴(spec-18 Y). web(캔버스) 은 창 자리·테두리·모니터가 뜻이 없어 거절합니다(yr_gui.h) ----
    bool Window::getPosition(int* x, int* y) const { *x = 0; *y = 0; return false; }
    bool Window::setPosition(int, int){ return false; }
    void Window::getSize(int* width, int* height) const {
        *width = isValid() ? gui.width : 0;
        *height = isValid() ? gui.height : 0;
    }
    void Window::getSafeArea(int* x, int* y, int* width, int* height) const {
        *x = 0;
        *y = 0;
        getSize(width, height);
    }
    int Window::getSoftKeyboardHeight() const { return 0; }
    bool Window::setSize(int, int){ return false; }
    bool Window::setRect(int, int, int, int){ return false; }
    bool Window::setDecorated(bool){ return false; }
    bool Window::isDecorated() const { return false; }
    bool Window::minimize(){ return false; }
    bool Window::maximize(){ return false; }
    bool Window::restore(){ return false; }
    bool Window::isMaximized() const { return false; }
    Array<MonitorInfo> Window::monitors(){ return {}; }
    int Window::monitorIndex() const { return -1; }
    bool Window::enterFullscreenWindow(const MonitorInfo&){ return false; }
    bool Window::exitFullscreenWindow(){ return false; }
    bool Window::isFullscreenWindow() const { return false; }

    void Window::setCursor(CursorShape shape){
        if(!isValid() || shape >= CursorShape::COUNT || gui.cursor == shape) return;
        gui.cursor = shape;
        static const char* const CSS[size_t(CursorShape::COUNT)] = {
            "default", "text", "pointer", "crosshair", "ew-resize", "ns-resize", "nwse-resize", "nesw-resize", "move", "not-allowed"
        };
        EM_ASM({ var c = specialHTMLTargets['!canvas']; if (c) c.style.cursor = UTF8ToString($0); }, CSS[size_t(shape)]);
    }
    CursorShape Window::cursor() const { return gui.cursor; }

    // ---- 내부 헤더(yr_gui_internal.h) ------------------------------------------
    // 대기 루프(spec-49 EL). 웹은 막아 기다릴 수 없어, 잘 때는 메인 루프를 멈추고 tick 을 그냥 끝냅니다(registerCallbacks 의 Module.yrResume 참고).
    // 브라우저 콜백(입력·크기·보임·초점·닫기)은 C 라 바로 원인을 쌓고 깨우고, JS 쪽 값은 Module.yrWake 가 깨웁니다.
    // 단일 스레드(pthread 없음)라 Context::wake 도 메인 스레드에서만 옵니다.
    void detail::signalWindowEvents(){
        EM_ASM({ if (Module.yrResume) Module.yrResume(); });
    }

    bool detail::takeWebWake(){
        return EM_ASM_INT({ var w = Module.yrWoken ? 1 : 0; Module.yrWoken = false; return w; }) != 0;
    }

    bool detail::pauseWindowEvents(TimePoint until, bool timed){
        if(gui.closed || !gui.instance) return false;
        double ms = -1;
        if(timed){
            const Duration d = until - TimePoint::now();
            if(d <= Duration::zero()) return false;   // 예정 시각
            ms = double((d.nanoseconds() + 999'999) / 1'000'000);   // 올림 — 일찍 깨면 다시 잠
        }
        // 이미 멈춰 있으면(타이머가 일찍 와서 다시 자는 등) 타이머만 새로 겁니다. 멈춤은 이 tick 이 끝난 뒤의 rAF 부터 걸립니다.
        const bool already = EM_ASM_INT({ return Module.yrSleeping ? 1 : 0; }) != 0;
        if(!already) emscripten_pause_main_loop();
        EM_ASM({
            Module.yrSleeping = true;
            if (Module.yrWakeTimer) clearTimeout(Module.yrWakeTimer);
            Module.yrWakeTimer = $0 >= 0 ? setTimeout(function() { Module.yrWakeTimer = 0; Module.yrResume(); }, $0) : 0;
        }, ms);
        return true;
    }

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
