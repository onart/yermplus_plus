#include "yr_gui.h"
#include "yr_gui_internal.h"
#include "yr_text_mirror.h"
#include "yr_storage.h"
#include "../core/yr_log.h"
#include "../core/yr_frame_stats.h"
#include "../core/yr_app.h"
#include <game-activity/native_app_glue/android_native_app_glue.h>
#include <jni.h>
#include "../core/yr_unique_ptr.h"
#include "../core/yr_string.h"
#include "../core/yr_array.h"
#include <atomic>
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
        // 창 insets(px, 변마다 systemBars ∪ displayCutout). INSETS_CHANGED·표면 붙음·크기 바뀜 때 읽음(getSafeArea).
        int insetLeft = 0, insetTop = 0, insetRight = 0, insetBottom = 0;
        int insetIme = 0;   // 소프트 키보드(IME insets 의 아래 변, px — getSoftKeyboardHeight, E6)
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
        UniquePtr<detail::InputState> input;   // 창과 함께 만들고 지움(TicketVector 가 이동 불가라 gui 초기화를 위해 포인터로)
        int32_t mouseButtons = 0;   // 마지막 마우스 buttonState(눌림·떼임을 차이로 구함)
        detail::TextMirror textMirror;   // 소프트 키보드 버퍼의 거울(확정 글의 차이 → 문자·지우기, R4)
        bool editorAction = false;       // IME 동작(완료 등)이 옴 — 이번 글을 낸 뒤 Enter 로(R3)
        bool fileRequestStarted = false; // 맨 앞 파일 요청을 Java(MainActivity)에 넘겼고 끝나기를 기다림
        Array<char16_t> contextUnits;   // setTextContext 안에서만(할당 재사용)
        Array<char16_t> imeUnits;  // 마지막으로 읽은 IME 버퍼 전체(cancelComposition 이 조합을 확정 글로 바꿔 되돌려 씀)
#if defined(YR_USE_GLES3)
        // GL3 의 GLFW, WebGL 의 캔버스 컨텍스트와 같은 자리입니다. 디스플레이·설정·컨텍스트는 창과 함께,
        // 표면은 ANativeWindow 가 붙어 있는 동안만(INIT_WINDOW 에서 만들고 TERM_WINDOW 에서 버림).
        EGLDisplay eglDisplay = EGL_NO_DISPLAY;
        EGLConfig eglConfig{};
        EGLContext eglContext = EGL_NO_CONTEXT;
        EGLSurface eglSurface = EGL_NO_SURFACE;
        bool eglContextLost = false;   // 잃음. detail::recreateGLContext 가 새로 만들 때까지 그대로
#endif
        CursorShape cursor = CursorShape::ARROW;   // setCursor 가 놓은 값(커서 없음 — 기억만)
        Window* instance{};
    }gui{};

    // ---- 대기 루프(spec-49 EL) ----
    // android_main 스레드의 루퍼. Context::wake 가 아무 스레드에서 ALooper_wake 로 깨웁니다(gui 는 창을 부술 때 통째로 비워서 따로 둠).
    static std::atomic<ALooper*> mainLooper{nullptr};
    // glue 의 소프트 키보드 글 콜백(Java UI 스레드)은 깃발(textInputState)만 세우고 루퍼를 깨우지 않습니다(games-activity 3.0.5).
    // 창이 있는 동안 감싸서 루퍼를 깨웁니다. 실제 키보드 글은 callbacks->onTextInputEvent 가 아니라 GameTextInput 에 든 사본을 부릅니다
    // (GameActivity 가 onCreate 때 그 주소를 GameTextInput_setEventCallback 으로 복사, 맥락은 activity) — 그래서 그쪽에 다시 등록합니다.
    // callbacks 만 바꿔 끼우던 때는 이 함수가 불리지 않아 다음 터치 전까지 글이 안 보였습니다(앱 요청 E4, YRExplorer 기기 확인).
    static void (*glueTextInputEvent)(GameActivity*, const GameTextInputState*) = nullptr;
    static void textInputEventWake(void* context, const GameTextInputState* state){
        if(glueTextInputEvent) glueTextInputEvent(static_cast<GameActivity*>(context), state);
        detail::wakeNextTick(WakeReason::INPUT);
        if(ALooper* l = mainLooper.load(std::memory_order_acquire)) ALooper_wake(l);
    }

    // ---- android_main 의 차례 ----
    // 한 프로세스에 액티비티가 겹치면(앞 것이 파괴되기 전에 새것이 뜸) android_main 도 둘이 함께 돕니다. 엔진 상태는 하나라 한 번에
    // 하나만 돌고, 나중에 뜬 쪽이 이깁니다: 앞 앱은 다음 pollEvents 에서 닫히고, 새 쪽은 그동안 명령에 답하며 기다립니다.
    static std::atomic<uint32_t> latestMain{0};    // 가장 나중에 뜬 android_main 의 번호(1 부터)
    static std::atomic<uint32_t> runningMain{0};   // 지금 앱을 돌리는 번호. 0 = 없음

    /// 더 나중에 뜬 android_main 이 기다림 → 이 앱은 닫혀야 함. 앱을 돌리는 스레드에서.
    static bool superseded(){
        return latestMain.load(std::memory_order_acquire) != runningMain.load(std::memory_order_relaxed);
    }

    /// 앱이 돌지 않는 동안 명령 하나를 기다려 답하고, 쌓인 입력은 버립니다.
    static void pumpIdle(android_app* app, int timeoutMs){
        int events;
        android_poll_source* source = nullptr;
        if(ALooper_pollOnce(timeoutMs, nullptr, &events, (void**)&source) >= 0 && source) source->process(app, source);
        if(android_input_buffer* ib = android_app_swap_input_buffers(app)){
            android_app_clear_key_events(ib);
            android_app_clear_motion_events(ib);
        }
        app->textInputState = 0;
    }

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
        // 현재 표면이면 먼저 떼어 냅니다. 컨텍스트도 함께 떼지만 살아 있고, 부르는 쪽이 setMainThread 로 다시 붙입니다.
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
        if(glueTextInputEvent){   // GameTextInput 의 사본을 glue 의 것으로 되돌림(위 textInputEventWake). 등록했으면 GameTextInput 은 있음
            if(GameTextInput* ti = GameActivity_getTextInput(gui.app->activity)){
                GameTextInput_setEventCallback(ti, reinterpret_cast<GameTextInputEventCallback>(glueTextInputEvent), gui.app->activity);
            }
        }
        glueTextInputEvent = nullptr;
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

    /// GameActivity 가 자바 쪽에서 받아 둔 창 insets 를 읽습니다(onAppCmd 안 — 그 사본은 INSETS_CHANGED 전에 채워짐).
    /// 상태바·내비 바(systemBars)와 컷아웃은 겹칠 수 있어 변마다 큰 값을 씁니다. 표면(SurfaceView)은 edge-to-edge 라 창 전체이고
    /// ANativeWindow 크기도 그 px 이라 insets 를 그대로 창 좌표에서 뺍니다.
    static void windowInsetsCallback(){
        if(!gui.app || !gui.app->activity) return;
        ARect bars{}, cutout{};
        GameActivity_getWindowInsets(gui.app->activity, GAMECOMMON_INSETS_TYPE_SYSTEM_BARS, &bars);
        GameActivity_getWindowInsets(gui.app->activity, GAMECOMMON_INSETS_TYPE_DISPLAY_CUTOUT, &cutout);
        gui.insetLeft = bars.left > cutout.left ? bars.left : cutout.left;
        gui.insetTop = bars.top > cutout.top ? bars.top : cutout.top;
        gui.insetRight = bars.right > cutout.right ? bars.right : cutout.right;
        gui.insetBottom = bars.bottom > cutout.bottom ? bars.bottom : cutout.bottom;
        ARect ime{};
        GameActivity_getWindowInsets(gui.app->activity, GAMECOMMON_INSETS_TYPE_IME, &ime);
        gui.insetIme = ime.bottom;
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
        // 하드웨어 자판의 문자(반복 입력도 문자는 냄 — PC 와 같게). 소프트 키보드가 떠 있는 동안의 글은 텍스트 입력 상태로
        // 받으므로(textStateCallback) 여기서는 받지 않습니다. 죽은 키(COMBINING_ACCENT 비트)는 inputText 가 범위 밖으로 거릅니다.
        if(e->action == AKEY_EVENT_ACTION_DOWN && e->unicodeChar != 0 && !GameActivity_isSoftwareKeyboardVisible(gui.app->activity)){
            detail::inputText(*gui.input, char32_t(uint32_t(e->unicodeChar)));
        }
        if(e->repeatCount > 0){
            if(e->action == AKEY_EVENT_ACTION_DOWN) detail::inputKeyRepeat(*gui.input, mapKey(e->keyCode));
            return;
        }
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

    /// 소프트 키보드(IME)의 텍스트 입력 상태에서 얻은 것. 콜백 안에서는 라이브러리 상태를 잡고 있으므로 거기서 바로 상태를 바꾸거나
    /// 응용단 콜백을 부르지 않고 여기 모았다가 콜백이 끝난 뒤 처리합니다.
    struct TextStateWork {
        Array<char16_t> units;       // 버퍼 전체(UTF-16 단위)
        int32_t composeStart = -1, composeEnd = -1;   // 조합 구역(단위 번호, 없으면 -1)
        int32_t selectionStart = -1, selectionEnd = -1;   // 선택(단위 번호, 끝이 커서)
    };

    /// GameTextInput 상태 → UTF-16 단위와 조합 구역. 글은 수정 UTF-8(UTF-16 단위마다 따로, 서로게이트도 3 바이트씩)이고,
    /// 구역(조합·선택)은 UTF-16 단위 번호입니다. 버퍼는 비우지 않습니다 — 확정마다 비우면 IME 가 바깥 커서 변경으로 보고 다음 조합을
    /// 끊습니다(R4, S23 삼성 키보드). 확정 글의 차이는 TextMirror 가 셉니다.
    static void textStateCallback(void* context, const GameTextInputState* st){
        TextStateWork& w = *static_cast<TextStateWork*>(context);
        const unsigned char* s = reinterpret_cast<const unsigned char*>(st->text_UTF8);
        const int32_t n = s ? st->text_length : 0;
        Array<char16_t>& units = w.units;
        for(int32_t i = 0; i < n;){
            const unsigned c = s[i];
            const int len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
            if(len == 0 || i + len > n){ ++i; continue; }
            uint32_t u = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
            bool ok = true;
            for(int k = 1; k < len; ++k){
                ok = ok && (s[i + k] & 0xC0) == 0x80;
                u = (u << 6) | (s[i + k] & 0x3F);
            }
            if(!ok){ ++i; continue; }
            if(u >= 0x10000){
                // 표준 UTF-8 의 4 바이트(수정 UTF-8 에는 없지만 받아 둠)
                units.pushBack(char16_t(0xD800 + ((u - 0x10000) >> 10)));
                units.pushBack(char16_t(0xDC00 + ((u - 0x10000) & 0x3FF)));
            }
            else{
                units.pushBack(char16_t(u));
            }
            i += len;
        }
        w.composeStart = st->composingRegion.start;
        w.composeEnd = st->composingRegion.end;
        w.selectionStart = st->selection.start;
        w.selectionEnd = st->selection.end;
    }

    // ---- 앱용 android 다리(yr_gui.h, 앱 요청 E1) ----
    _JavaVM* android::javaVM(){
        return gui.app && gui.app->activity ? gui.app->activity->vm : nullptr;
    }

    _jobject* android::activity(){
        return gui.app && gui.app->activity ? gui.app->activity->javaGameActivity : nullptr;
    }

    android::JniScope::JniScope(){
        JavaVM* vm = javaVM();
        if(!vm) return;
        if(vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_EDETACHED){
            if(vm->AttachCurrentThread(&env, nullptr) != JNI_OK){ env = nullptr; return; }
            attached = true;
        }
        if(env && env->PushLocalFrame(32) != 0){ env->ExceptionClear(); framed = false; }
        else framed = env != nullptr;
    }

    android::JniScope::~JniScope(){
        if(!env) return;
        if(env->ExceptionCheck()) env->ExceptionClear();
        if(framed) env->PopLocalFrame(nullptr);
        if(attached) javaVM()->DetachCurrentThread();
    }

    bool android::JniScope::failed(){
        if(!env->ExceptionCheck()) return false;
        env->ExceptionClear();
        return true;
    }

    using android::JniScope;

    static void windowCloseCallback(){
        gui.closed = true;
    }

    /// 새 표면이 붙음. 이전 표면과 주소가 같을 수 있으므로 세대로 구분합니다.
    static void surfaceAttachedCallback(ANativeWindow* w){
        // 소프트 키보드 글이 잠든 대기 루프를 깨우게 GameTextInput 에 등록(spec-49 EL, 위 textInputEventWake — 앱 요청 E4·E14).
        // 창을 만들 때가 아니라 여기인 까닭: GameActivity 는 onCreate 네이티브 호출에서 GameActivity_onCreate(android_main 스레드
        // 시작) 뒤에야 GameTextInput 을 만들고 glue 의 것을 등록하므로, 창 만들기가 그보다 빠르면 GameTextInput 이 nullptr 이거나
        // 우리 등록이 덮입니다(E14 — S23 시작 때 SIGSEGV). 표면은 UI 스레드가 그 호출을 마친 뒤(surfaceCreated)에 오고, 키보드도 표면이
        // 있어야 뜹니다. glue 의 것은 callbacks 에 그대로 있습니다(GameActivity 가 복사해 간 것과 같은 주소).
        // 표면이 붙을 때마다 다시 등록합니다(같은 것을 다시 넣어도 무해, 액티비티가 다시 만들어져 GameTextInput 이 새로 생겨도 맞음).
        if(GameTextInput* ti = GameActivity_getTextInput(gui.app->activity)){
            if(!glueTextInputEvent) glueTextInputEvent = gui.app->activity->callbacks->onTextInputEvent;
            GameTextInput_setEventCallback(ti, textInputEventWake, gui.app->activity);
        }
        else LOGWITH("GameTextInput not ready at surface attach: soft keyboard text will not wake the wait loop");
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
        if(gui.instance) gui.instance->setMainThread();   // 바로 표면 없이 다시 붙임: 화면 노드는 표면이 돌아올 때까지 부르지 않으므로, 두면 그동안의 그래픽스 호출이 모두 헛돎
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
        // 깬 원인(spec-49 EL): 표면이 붙음·크기·설정·다시 그리기 요청·다시 보임은 반드시 한 장(WINDOW), 그 밖은 INPUT
        const bool redraw = cmd == APP_CMD_INIT_WINDOW || cmd == APP_CMD_WINDOW_RESIZED || cmd == APP_CMD_CONFIG_CHANGED
                            || cmd == APP_CMD_WINDOW_REDRAW_NEEDED || cmd == APP_CMD_CONTENT_RECT_CHANGED || cmd == APP_CMD_START;
        detail::addWakeReason(redraw ? WakeReason::WINDOW : WakeReason::INPUT);
        switch(cmd){
            case APP_CMD_INIT_WINDOW:
                if(p->window) surfaceAttachedCallback(p->window);
                windowInsetsCallback();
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
                windowInsetsCallback();
                break;
            case APP_CMD_WINDOW_INSETS_CHANGED: windowInsetsCallback(); break;
            case APP_CMD_GAINED_FOCUS: windowFocusCallback(1); break;
            case APP_CMD_LOST_FOCUS:   windowFocusCallback(0); break;
            case APP_CMD_DESTROY:      windowCloseCallback();    break;
            // 화면에서 완전히 사라짐/다시 보임. PC 최소화·웹 탭 숨김과 같은 자리입니다.
            case APP_CMD_STOP:         windowMinimizedCallback(1); break;
            case APP_CMD_START:        windowMinimizedCallback(0); break;
            // 아래는 응용단에 알리는 길(3단계의 이벤트 전달)이 생기면 연결합니다. 지금은 로그만.
            // PAUSE/RESUME 은 초점(GAINED/LOST_FOCUS)과 거의 겹칩니다(멀티 윈도우에서 보이지만 앞이 아닐 때 차이).
            // SAVE_STATE 는 곧 프로세스가 죽을 수 있으니 저장하라는 신호입니다(glue 의 savedState 로 넘김).
            case APP_CMD_EDITOR_ACTION: gui.editorAction = true; break;   // 글을 낸 뒤 Enter 로(pollEvents)
            // 앱 설정 자동 저장(spec-55 ST2): onPause 와 SAVE_STATE(곧 죽을 수 있음). 바뀐 것이 없으면 쓰지 않음.
            case APP_CMD_PAUSE:        LOGWITH("pause");      detail::storageLifecycleSave(); break;
            case APP_CMD_RESUME:       LOGWITH("resume");     break;
            case APP_CMD_SAVE_STATE:   LOGWITH("save state"); detail::storageLifecycleSave(); break;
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
        gui.input = makeUnique<detail::InputState>();
        gui.fileRequestStarted = false;   // 앞 창이 기다리던 고르기는 Java 쪽에 끝난 채 남아도 다음 요청이 덮어씀
#if defined(YR_USE_GLES3)
        if(!createEGL()){
            destroyEGL();
            return pWindow(nullptr);
        }
#endif
        gui.app->onAppCmd = onAppCmd;
        // 소프트 키보드 글의 깨움 등록은 표면이 붙을 때(surfaceAttachedCallback — E14).
        android_app_set_motion_event_filter(gui.app, nullptr); // 터치 외 입력 받음
        // 마우스 휠 축은 기본으로 꺼져 있습니다(X, Y 만 켜져 있음).
        GameActivityPointerAxes_enableAxis(AMOTION_EVENT_AXIS_VSCROLL);
        GameActivityPointerAxes_enableAxis(AMOTION_EVENT_AXIS_HSCROLL);

        if(gui.app->window){
            // 창보다 표면이 먼저 와 있던 경우. INIT_WINDOW 는 이미 지나갔으므로 여기서 붙입니다.
            surfaceAttachedCallback(gui.app->window);
            windowInsetsCallback();
        }
        else{
            gui.width = 0;
            gui.height = 0;
            gui.surfaceLost = true;
        }

        // 차례를 기다리는 동안(beginAndroidMain) 지나간 상태. 기다리지 않았으면 명령이 아직 파이프에 있어 둘 다 기본값입니다.
        gui.minimized = gui.app->activityState == APP_CMD_STOP;
        gui.active = gui.app->userData != nullptr;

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
        if(superseded()) gui.closed = true;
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
            if(ib->keyEventsCount || ib->motionEventsCount) detail::addWakeReason(WakeReason::INPUT);   // spec-49 EL
            for(uint64_t i = 0; i < ib->keyEventsCount; i++){
                keyCallback(&ib->keyEvents[i]);
            }
            if(ib->keyEventsCount) android_app_clear_key_events(ib);

            for(uint64_t i = 0; i < ib->motionEventsCount; i++){
                motionCallback(&ib->motionEvents[i]);
            }
            if(ib->motionEventsCount) android_app_clear_motion_events(ib);
        }

        // 소프트 키보드의 글. 깃발을 먼저 내리고 읽어, 읽는 사이 바뀐 것은 다음 번에 다시 봅니다. 버퍼는 입력칸의 글로 채워 두므로
        // (setTextContext — 빈 버퍼의 지우기는 gti 가 삼켜 오지 않음, R2) 캐럿 앞이 줄었으면 그만큼 BACKSPACE, 뒤가 줄었으면 DEL 을
        // 누르고 떼고, 늘어난 글은 문자로. 한 번 읽은 것 안에서는 지우기가 문자보다 먼저입니다. 키로 나타낼 수 없는 바뀜은 버리고,
        // 다음 setTextContext 가 버퍼를 입력칸 글로 되돌립니다.
        if(gui.app->textInputState){
            gui.app->textInputState = 0;
            TextStateWork w;
            GameActivity_getTextInputState(gui.app->activity, textStateCallback, &w);
            uint32_t erase = 0, eraseForward = 0;
            Array<char32_t> text;
            gui.textMirror.update(w.units.data(), int32_t(w.units.size()), w.composeStart, w.composeEnd, w.selectionStart, w.selectionEnd,
                &erase, &eraseForward, &text);
            for(uint32_t i = 0; i < erase; ++i){
                detail::inputKey(*gui.input, Key::BACKSPACE, true);
                detail::inputKey(*gui.input, Key::BACKSPACE, false);
            }
            for(uint32_t i = 0; i < eraseForward; ++i){
                detail::inputKey(*gui.input, Key::DEL, true);
                detail::inputKey(*gui.input, Key::DEL, false);
            }
            for(char32_t c : text) detail::inputText(*gui.input, c);
            // 조합 중 글 = 조합 구역(TextMirror 와 같은 거름 — 맞지 않는 구역은 조합 없음). 커서는 구역 안의 선택 끝(코드 포인트).
            Array<char32_t> comp;
            uint32_t cursor = 0;
            const int32_t size = int32_t(w.units.size()), cs = w.composeStart, ce = w.composeEnd;
            if(cs >= 0 && ce > cs && ce <= size){
                const int32_t caret = w.selectionEnd < cs ? cs : w.selectionEnd > ce ? ce : w.selectionEnd;
                for(int32_t i = cs; i < ce; ++i){
                    const char16_t u = w.units[size_t(i)];
                    if(i == caret) cursor = uint32_t(comp.size());
                    if(u >= 0xD800 && u <= 0xDBFF && i + 1 < ce && w.units[size_t(i) + 1] >= 0xDC00 && w.units[size_t(i) + 1] <= 0xDFFF){
                        comp.pushBack(char32_t(0x10000 + ((u - 0xD800) << 10) + (w.units[size_t(i) + 1] - 0xDC00)));
                        ++i;
                    }
                    else comp.pushBack(char32_t(u));
                }
                if(caret >= ce) cursor = uint32_t(comp.size());
            }
            detail::inputComposition(*gui.input, comp.data(), comp.size(), cursor);
            gui.imeUnits.swap(w.units);
        }
        // IME 동작(완료·이동·검색 등, 값은 버림)은 Enter 를 누르고 뗀 것으로 — web 의 숨긴 입력칸 Enter 와 같은 꼴(R3).
        // 동작 직전에 IME 가 조합을 끝내 확정하므로 그 글을 낸 뒤에 둡니다(명령은 글보다 먼저 처리되므로 미뤄 둔 것).
        if(gui.editorAction){
            gui.editorAction = false;
            detail::inputKey(*gui.input, Key::ENTER, true);
            detail::inputKey(*gui.input, Key::ENTER, false);
        }

        // 합성 입력(spec-42 IG-0). 실제 입력 뒤, 클립보드 읽기 전.
        detail::applyInjected(*gui.input);
        if(!gui.input) return true;   // 콜백이 창을 부순 경우

        // 클립보드 요청. ClipboardManager 를 JNI 로 부릅니다(android 10 부터 초점이 있는 앱만 읽을 수 있음 — 못 읽으면 빈 글).
        if(!gui.input->clipboardRequests.empty()){
            String text;
            {
                JniScope j;
                JNIEnv* env = j.env;
                do{
                    if(!env) break;
                    jobject act = gui.app->activity->javaGameActivity;
                    jclass actCls = env->GetObjectClass(act);
                    jmethodID getSys = env->GetMethodID(actCls, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
                    if(j.failed() || !getSys) break;
                    jobject cm = env->CallObjectMethod(act, getSys, env->NewStringUTF("clipboard"));
                    if(j.failed() || !cm) break;
                    jmethodID getClip = env->GetMethodID(env->GetObjectClass(cm), "getPrimaryClip", "()Landroid/content/ClipData;");
                    if(j.failed() || !getClip) break;
                    jobject clip = env->CallObjectMethod(cm, getClip);
                    if(j.failed() || !clip) break;
                    jclass clipCls = env->GetObjectClass(clip);
                    jmethodID count = env->GetMethodID(clipCls, "getItemCount", "()I");
                    jmethodID itemAt = env->GetMethodID(clipCls, "getItemAt", "(I)Landroid/content/ClipData$Item;");
                    if(j.failed() || !count || !itemAt || env->CallIntMethod(clip, count) <= 0 || j.failed()) break;
                    jobject item = env->CallObjectMethod(clip, itemAt, 0);
                    if(j.failed() || !item) break;
                    jmethodID coerce = env->GetMethodID(env->GetObjectClass(item), "coerceToText", "(Landroid/content/Context;)Ljava/lang/CharSequence;");
                    if(j.failed() || !coerce) break;
                    jobject seq = env->CallObjectMethod(item, coerce, act);
                    if(j.failed() || !seq) break;
                    jmethodID toString = env->GetMethodID(env->GetObjectClass(seq), "toString", "()Ljava/lang/String;");
                    if(j.failed() || !toString) break;
                    jstring str = static_cast<jstring>(env->CallObjectMethod(seq, toString));
                    if(j.failed() || !str) break;
                    // UTF-16 → UTF-8. 짝 없는 서로게이트는 U+FFFD 로
                    const jsize len = env->GetStringLength(str);
                    const jchar* u = env->GetStringChars(str, nullptr);
                    if(!u) break;
                    text.reserve(size_t(len));
                    for(jsize i = 0; i < len; ++i){
                        uint32_t c = u[i];
                        if(c >= 0xD800 && c <= 0xDBFF && i + 1 < len && u[i + 1] >= 0xDC00 && u[i + 1] <= 0xDFFF){
                            c = 0x10000 + ((c - 0xD800) << 10) + (u[i + 1] - 0xDC00);
                            ++i;
                        }
                        else if(c >= 0xD800 && c <= 0xDFFF){
                            c = 0xFFFD;
                        }
                        if(c < 0x80){ text += char(c); }
                        else if(c < 0x800){ text += char(0xC0 | (c >> 6)); text += char(0x80 | (c & 0x3F)); }
                        else if(c < 0x10000){ text += char(0xE0 | (c >> 12)); text += char(0x80 | ((c >> 6) & 0x3F)); text += char(0x80 | (c & 0x3F)); }
                        else{ text += char(0xF0 | (c >> 18)); text += char(0x80 | ((c >> 12) & 0x3F)); text += char(0x80 | ((c >> 6) & 0x3F)); text += char(0x80 | (c & 0x3F)); }
                    }
                    env->ReleaseStringChars(str, u);
                }while(false);
            }
            detail::deliverClipboard(*gui.input, text.cStr(), text.size());
            if(!gui.input) return true;   // 콜백이 창을 부순 경우(gui 는 정적이라 읽어도 됨)
        }

        // 파일 고르기. 맨 앞 요청을 MainActivity(yrRequestOpenFile·yrRequestSaveFile)에 넘기고, 다음 pollEvents 부터 yrFileState 로
        // 끝났는지 봅니다(고르기·읽기·쓰기는 Java 가 UI 스레드와 일꾼 스레드에서). 끝나면 결과를 꺼내 콜백에 넘깁니다.
        if(!gui.input->fileRequests.empty()){
            const detail::InputState::FileRequest& req = gui.input->fileRequests[0];
            const bool save = req.save;
            // 0 이어 감, 1 끝(취소·실패 포함 — 결과는 아래 값)
            int done = 0;
            bool ok = false;
            Array<uint8_t> opened;
            String name;
            {
                JniScope j;
                JNIEnv* env = j.env;
                do{
                    if(!env){ done = 1; break; }
                    jobject act = gui.app->activity->javaGameActivity;
                    jclass actCls = env->GetObjectClass(act);
                    if(!gui.fileRequestStarted){
                        jboolean started = JNI_FALSE;
                        if(save){
                            jmethodID m = env->GetMethodID(actCls, "yrRequestSaveFile", "(Ljava/lang/String;Ljava/lang/String;[B)Z");
                            if(j.failed() || !m){ done = 1; break; }
                            jbyteArray bytes = env->NewByteArray(jsize(req.data.size()));
                            if(j.failed() || !bytes){ done = 1; break; }
                            if(!req.data.empty()) env->SetByteArrayRegion(bytes, 0, jsize(req.data.size()), reinterpret_cast<const jbyte*>(req.data.data()));
                            started = env->CallBooleanMethod(act, m, env->NewStringUTF(req.text.cStr()), env->NewStringUTF(req.mime.cStr()), bytes);
                        }
                        else{
                            jmethodID m = env->GetMethodID(actCls, "yrRequestOpenFile", "(Ljava/lang/String;)Z");
                            if(j.failed() || !m){ done = 1; break; }
                            started = env->CallBooleanMethod(act, m, env->NewStringUTF(req.text.cStr()));
                        }
                        if(j.failed() || !started){ done = 1; break; }
                        gui.fileRequestStarted = true;
                        break;
                    }
                    jmethodID stateM = env->GetMethodID(actCls, "yrFileState", "()I");
                    if(j.failed() || !stateM){ done = 1; break; }
                    const jint st = env->CallIntMethod(act, stateM);
                    if(j.failed()){ done = 1; break; }
                    if(st != 2) break;   // 아직 고르는 중
                    done = 1;
                    jmethodID okM = env->GetMethodID(actCls, "yrFileOk", "()Z");
                    jmethodID dataM = env->GetMethodID(actCls, "yrFileData", "()[B");
                    jmethodID nameM = env->GetMethodID(actCls, "yrFileName", "()Ljava/lang/String;");
                    jmethodID resetM = env->GetMethodID(actCls, "yrFileReset", "()V");
                    if(j.failed() || !okM || !dataM || !nameM || !resetM) break;
                    ok = env->CallBooleanMethod(act, okM) == JNI_TRUE;
                    if(j.failed()){ ok = false; break; }
                    if(ok && !save){
                        jbyteArray bytes = static_cast<jbyteArray>(env->CallObjectMethod(act, dataM));
                        if(j.failed()){ ok = false; break; }
                        const jsize len = bytes ? env->GetArrayLength(bytes) : 0;
                        opened.resize(size_t(len));
                        if(len > 0) env->GetByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(opened.data()));
                        jstring str = static_cast<jstring>(env->CallObjectMethod(act, nameM));
                        if(j.failed()){ ok = false; break; }
                        if(str){
                            // 수정 UTF-8(널·보조 문자 꼴이 다름)이지만 표시 이름이라 그대로 씁니다.
                            const char* u = env->GetStringUTFChars(str, nullptr);
                            if(u){ name = u; env->ReleaseStringUTFChars(str, u); }
                        }
                    }
                    env->CallVoidMethod(act, resetM);
                }while(false);
            }
            if(done){
                gui.fileRequestStarted = false;
                if(save) detail::deliverSaveFile(*gui.input, ok);
                else if(ok) detail::deliverOpenFile(*gui.input, opened.data(), opened.size(), name.cStr());
                else detail::deliverOpenFile(*gui.input, nullptr, 0, "");
                if(!gui.input) return true;   // 콜백이 창을 부순 경우
            }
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

    bool detail::recreateGLContext(){
        if(gui.eglDisplay == EGL_NO_DISPLAY || !gui.instance) return false;
        destroyEGLSurface();
        eglMakeCurrent(gui.eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if(gui.eglContext != EGL_NO_CONTEXT) eglDestroyContext(gui.eglDisplay, gui.eglContext);
        const EGLint ctxAttribs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
        gui.eglContext = eglCreateContext(gui.eglDisplay, gui.eglConfig, EGL_NO_CONTEXT, ctxAttribs);
        // 컨텍스트를 못 만들어도 표면은 되돌려 둠(다음 시도가 그대로 쓰게)
        if(!gui.surfaceLost && gui.app->window){
            createEGLSurface(gui.app->window);
            ++gui.surfaceGeneration;   // 스왑 간격을 새 표면에 다시 넣게
        }
        if(gui.eglContext == EGL_NO_CONTEXT){
            LOGWITH("Failed to recreate GLES3 context:", eglGetError());
            return false;
        }
        gui.eglContextLost = false;
        gui.instance->setMainThread();
        return eglGetCurrentContext() == gui.eglContext;
    }

    void Window::glRefreshInterval(int count){
        if(gui.eglDisplay != EGL_NO_DISPLAY) eglSwapInterval(gui.eglDisplay, count);
    }

    bool Window::glPresent(){
        if(!isValid() || gui.eglContextLost) return !gui.eglContextLost;
        if(gui.eglSurface == EGL_NO_SURFACE) return true;
        bool swapped;
        {
            detail::FrameWait wait;   // 프레임 통계의 대기(yr_frame_stats.h)
            swapped = eglSwapBuffers(gui.eglDisplay, gui.eglSurface) != EGL_FALSE;
        }
        if(swapped) return true;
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

    void Window::setClipboardText(const char* textu8){
        if(!isValid() || !textu8) return;
        // UTF-8 → UTF-16(NewStringUTF 는 수정 UTF-8 을 받으므로 4 바이트 글자를 위해 직접 바꿈). 깨진 바이트는 U+FFFD 로
        Array<jchar> u;
        const unsigned char* s = reinterpret_cast<const unsigned char*>(textu8);
        for(size_t i = 0; s[i];){
            const unsigned c = s[i];
            const int len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
            uint32_t v = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
            bool ok = len != 0;
            for(int k = 1; ok && k < len; ++k){
                ok = (s[i + k] & 0xC0) == 0x80;   // 끝의 0 도 여기서 걸림
                v = (v << 6) | (s[i + k] & 0x3F);
            }
            if(!ok){ u.pushBack(0xFFFD); ++i; continue; }
            i += size_t(len);
            if(v >= 0x10000 && v <= 0x10FFFF){
                u.pushBack(jchar(0xD800 + ((v - 0x10000) >> 10)));
                u.pushBack(jchar(0xDC00 + ((v - 0x10000) & 0x3FF)));
            }
            else if(v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)){
                u.pushBack(0xFFFD);
            }
            else{
                u.pushBack(jchar(v));
            }
        }
        JniScope j;
        JNIEnv* env = j.env;
        if(!env) return;
        jobject act = gui.app->activity->javaGameActivity;
        jmethodID getSys = env->GetMethodID(env->GetObjectClass(act), "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
        if(j.failed() || !getSys) return;
        jobject cm = env->CallObjectMethod(act, getSys, env->NewStringUTF("clipboard"));
        if(j.failed() || !cm) return;
        jclass clipCls = env->FindClass("android/content/ClipData");
        if(j.failed() || !clipCls) return;
        jmethodID newPlain = env->GetStaticMethodID(clipCls, "newPlainText", "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;");
        if(j.failed() || !newPlain) return;
        const jchar none = 0;
        jstring str = env->NewString(u.empty() ? &none : u.data(), jsize(u.size()));
        if(j.failed() || !str) return;
        jobject clip = env->CallStaticObjectMethod(clipCls, newPlain, env->NewStringUTF(""), str);
        if(j.failed() || !clip) return;
        jmethodID setClip = env->GetMethodID(env->GetObjectClass(cm), "setPrimaryClip", "(Landroid/content/ClipData;)V");
        if(j.failed() || !setClip) return;
        env->CallVoidMethod(cm, setClip, clip);
        if(j.failed()) LOGWITH("setPrimaryClip failed");
    }

    // GameActivity 가 Java 메인 스레드로 넘겨 부릅니다(아무 스레드에서나 됨).
    void Window::showSoftKeyboard(){
        if(!isValid()) return;
        // 내려 있는 동안 남은 버퍼를 비우고 띄웁니다. 떠 있는 동안 비우면 IME 가 조합을 끊으므로(R4) 그때는 그대로 둡니다.
        if(!GameActivity_isSoftwareKeyboardVisible(gui.app->activity)){
            GameTextInputState ns{};
            ns.text_UTF8 = "";
            ns.text_length = 0;
            ns.selection = { 0, 0 };
            ns.composingRegion = { SPAN_UNDEFINED, SPAN_UNDEFINED };
            GameActivity_setTextInputState(gui.app->activity, &ns);
            gui.textMirror.reset();
            gui.imeUnits.clear();
            detail::clearComposition(*gui.input);
        }
        GameActivity_showSoftInput(gui.app->activity, 0);
    }

    void Window::hideSoftKeyboard(){
        if(!isValid()) return;
        GameActivity_hideSoftInput(gui.app->activity, 0);
    }

    // 조합 구역을 지운 같은 글을 IME 에 되돌려 써서 조합을 끝내고(조합 글은 확정 글로 남음 — 입력칸이 이미 넣은 것), 거울도 그 글을
    // 낸 것으로 맞춥니다(뒤에 IME 가 같은 글을 확정으로 보내도 차이가 없음).
    void Window::cancelComposition(){
        if(!isValid()) return;
        if(gui.input->composing.empty()) return;
        detail::clearComposition(*gui.input);
        const Array<char16_t>& u = gui.imeUnits;
        String text;   // 수정 UTF-8(단위마다 — 서로게이트도 3 바이트씩)
        for(char16_t c : u){
            if(c < 0x80 && c != 0) text.pushBack(char(c));
            else if(c < 0x800){
                text.pushBack(char(0xC0 | (c >> 6)));
                text.pushBack(char(0x80 | (c & 0x3F)));
            }
            else{
                text.pushBack(char(0xE0 | (c >> 12)));
                text.pushBack(char(0x80 | ((c >> 6) & 0x3F)));
                text.pushBack(char(0x80 | (c & 0x3F)));
            }
        }
        GameTextInputState ns{};
        ns.text_UTF8 = text.cStr();
        ns.text_length = int32_t(text.size());
        ns.selection = { int32_t(u.size()), int32_t(u.size()) };
        ns.composingRegion = { SPAN_UNDEFINED, SPAN_UNDEFINED };
        GameActivity_setTextInputState(gui.app->activity, &ns);
        gui.textMirror.reset(u.data(), int32_t(u.size()), int32_t(u.size()), int32_t(u.size()));
    }

    // 입력칸의 글·선택을 IME 버퍼에 씁니다(R2 — 이미 있던 글을 지우는 키가 gti 에 삼켜지지 않게). 거울이 본 것과 같으면(IME 가
    // 친 글을 입력칸이 그대로 받음) 쓰지 않습니다 — 확정마다 쓰면 IME 가 다음 조합을 끊으므로(R4) 엔진 쪽에서 바뀐 때(캐럿 옮김·붙이기·
    // 처음 채움·거른 글)만 씁니다. 조합 중에는 쓰지 않습니다(조합이 끝난 뒤 다음 프레임에).
    void Window::setTextContext(const char32_t* chars, size_t count, uint32_t selectionStart, uint32_t selectionEnd){
        if(!isValid()) return;
        if(!gui.input->composing.empty()) return;
        Array<char16_t>& u = gui.contextUnits;
        u.clear();
        int32_t ss = -1, se = -1;
        for(size_t i = 0; i <= count; ++i){
            if(i == selectionStart) ss = int32_t(u.size());
            if(i == selectionEnd) se = int32_t(u.size());
            if(i == count) break;
            const char32_t c = chars[i];
            if(c >= 0x10000 && c <= 0x10FFFF){
                u.pushBack(char16_t(0xD800 + ((c - 0x10000) >> 10)));
                u.pushBack(char16_t(0xDC00 + ((c - 0x10000) & 0x3FF)));
            }
            else u.pushBack(char16_t(c));
        }
        if(ss < 0) ss = int32_t(u.size());
        if(se < 0) se = int32_t(u.size());
        if(ss > se){ const int32_t t = ss; ss = se; se = t; }
        const Array<char16_t>& sent = gui.textMirror.sent();
        bool same = sent.size() == u.size() && gui.textMirror.selectionStart() == ss && gui.textMirror.selectionEnd() == se;
        for(size_t i = 0; same && i < u.size(); ++i) same = sent[i] == u[i];
        if(same) return;
        String text;   // 수정 UTF-8(단위마다 — 서로게이트도 3 바이트씩)
        for(char16_t c : u){
            if(c < 0x80 && c != 0) text.pushBack(char(c));
            else if(c < 0x800){
                text.pushBack(char(0xC0 | (c >> 6)));
                text.pushBack(char(0x80 | (c & 0x3F)));
            }
            else{
                text.pushBack(char(0xE0 | (c >> 12)));
                text.pushBack(char(0x80 | ((c >> 6) & 0x3F)));
                text.pushBack(char(0x80 | (c & 0x3F)));
            }
        }
        GameTextInputState ns{};
        ns.text_UTF8 = text.cStr();
        ns.text_length = int32_t(text.size());
        ns.selection = { ss, se };
        ns.composingRegion = { SPAN_UNDEFINED, SPAN_UNDEFINED };
        GameActivity_setTextInputState(gui.app->activity, &ns);
        gui.textMirror.reset(u.data(), int32_t(u.size()), ss, se);
        gui.imeUnits.assign(u.data(), u.size());
    }

    // OS IME 의 후보 창 자리는 IME 가 정합니다(GameTextInput 에 커서 사각형을 넘기는 길이 없음).
    void Window::setTextCaret(vec2, vec2){}

    // ---- 창 꼴(spec-18 Y). android 은 창 자리·테두리·모니터가 뜻이 없어 거절합니다(yr_gui.h) ----
    bool Window::getPosition(int* x, int* y) const { *x = 0; *y = 0; return false; }
    bool Window::setPosition(int, int){ return false; }
    void Window::getSize(int* width, int* height) const {
        *width = isValid() ? (gui.surfaceLost ? 0 : gui.width) : 0;
        *height = isValid() ? (gui.surfaceLost ? 0 : gui.height) : 0;
    }
    void Window::getSafeArea(int* x, int* y, int* width, int* height) const {
        int w = 0, h = 0;
        getSize(&w, &h);
        // 창 안으로 자름(insets 가 창보다 크거나 음수인 순간 — 회전 중 크기·insets 가 따로 올 때)
        int l = gui.insetLeft < 0 ? 0 : (gui.insetLeft > w ? w : gui.insetLeft);
        int t = gui.insetTop < 0 ? 0 : (gui.insetTop > h ? h : gui.insetTop);
        int r = w - (gui.insetRight < 0 ? 0 : gui.insetRight);
        int b = h - (gui.insetBottom < 0 ? 0 : gui.insetBottom);
        if(r < l) r = l;
        if(b < t) b = t;
        if(w == 0 || h == 0){ l = 0; t = 0; r = 0; b = 0; }
        *x = l;
        *y = t;
        *width = r - l;
        *height = b - t;
    }
    int Window::getSoftKeyboardHeight() const {
        int w = 0, h = 0;
        getSize(&w, &h);
        if(w == 0 || h == 0 || gui.insetIme <= 0) return 0;
        return gui.insetIme > h ? h : gui.insetIme;
    }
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
    // android 는 커서가 없어 값만 기억합니다.
    void Window::setCursor(CursorShape shape){ if(isValid() && shape < CursorShape::COUNT) gui.cursor = shape; }
    CursorShape Window::cursor() const { return gui.cursor; }

    void setAndroidApp(void* app){
        // 같은 프로세스에서 android_main 이 다시 돌 수 있습니다(액티비티만 다시 만들어짐 — 시스템 색 바뀜 등). 그때는 스레드도 루퍼도 새것이라
        // 매번 바꿉니다(앱 요청 E31 — 처음 것만 쥐어 Context::wake 가 옛 루퍼를 깨웠음).
        gui.app = (android_app*)app;
        ALooper* const looper = gui.app->looper;
        if(mainLooper.load(std::memory_order_relaxed) != looper){
            ALooper_acquire(looper);   // 놓지 않음: 다른 스레드의 늦은 wake 가 옛 루퍼를 쥐고 있을 수 있음(다시 도는 횟수만큼만 남음)
            mainLooper.store(looper, std::memory_order_release);
        }
    }

    /// 이 android_main 이 앱을 돌릴 차례를 기다립니다(위 「android_main 의 차례」). false 면 기다리는 사이 액티비티가 파괴됐거나 더 나중 것이
    /// 떠서 돌리지 않음 — 이미 뒷정리까지 했으니 그대로 끝내면 됩니다.
    bool beginAndroidMain(void* p){
        android_app* app = (android_app*)p;
        const uint32_t me = latestMain.fetch_add(1, std::memory_order_acq_rel) + 1;
        uint32_t none = 0;
        if(runningMain.compare_exchange_strong(none, me, std::memory_order_acq_rel)) return true;
        LOGWITH("another android_main is running: closing it and waiting");
        app->onAppCmd = [](android_app* a, int32_t cmd){   // 초점만 기억(Window::create 가 읽음)
            if(cmd == APP_CMD_GAINED_FOCUS) a->userData = a;
            else if(cmd == APP_CMD_LOST_FOCUS) a->userData = nullptr;
        };
        bool mine = false;
        while(!mine && !app->destroyRequested && latestMain.load(std::memory_order_acquire) == me){
            detail::signalWindowEvents();   // 대기 꼴로 잠든 앞 앱이 superseded 를 보게(막 시작하는 중이면 루퍼가 아직 없어 되풀이)
            pumpIdle(app, 10);
            none = 0;
            mine = runningMain.compare_exchange_strong(none, me, std::memory_order_acq_rel);
        }
        app->onAppCmd = nullptr;
        if(mine) return true;
        if(!app->destroyRequested) GameActivity_finish(app->activity);
        while(!app->destroyRequested) pumpIdle(app, -1);
        return false;
    }

    /// 앱이 끝난 뒤(스스로 닫음·시작 실패 포함) 차례를 넘기고, 액티비티를 닫게 한 다음 파괴될 때까지 명령에 답합니다.
    void endAndroidMain(void* p){
        android_app* app = (android_app*)p;
        app->onAppCmd = nullptr;
        runningMain.store(0, std::memory_order_release);
        if(!app->destroyRequested) GameActivity_finish(app->activity);
        while(!app->destroyRequested) pumpIdle(app, -1);
    }

    void* detail::androidApp(){
        return gui.app;
    }

    bool detail::androidStopped(){
        return gui.minimized;
    }

    // ---- 내부 헤더(yr_gui_internal.h) ------------------------------------------
    // 대기 루프(spec-49 EL). 루퍼에 걸린 것(명령·입력 — glue 가 파이프에 씀)이 있으면 처리하지 않고 돌아옵니다 — 처리는 pollEvents 가
    // beginInputFrame 뒤에 합니다(초점 잃음의 떼기가 이번 프레임 것이 되게). 루퍼의 파이프는 읽을 때까지 계속 깨어 있습니다.
    // 시간 제한은 밀리초(올림).
    void detail::waitWindowEvents(TimePoint until, bool timed){
        for(;;){
            if(detail::wakePending() || gui.closed || superseded() || !gui.app || gui.app->destroyRequested || gui.app->textInputState || gui.editorAction) return;
            int timeoutMs = -1;
            if(timed){
                const Duration d = until - TimePoint::now();
                if(d <= Duration::zero()) return;   // 예정 시각
                const int64_t ms = (d.nanoseconds() + 999'999) / 1'000'000;
                timeoutMs = ms > 0x7fffffff ? 0x7fffffff : int(ms);
            }
            int events;
            void* data;
            const int r = ALooper_pollOnce(timeoutMs, nullptr, &events, &data);
            if(r >= 0 || r == ALOOPER_POLL_TIMEOUT || r == ALOOPER_POLL_ERROR) return;   // 걸린 것 있음 / 예정 시각 / 오류(늘 도는 쪽으로)
            // ALOOPER_POLL_WAKE·CALLBACK: 쌓인 원인·깃발을 다시 봄
        }
    }

    void detail::signalWindowEvents(){
        if(ALooper* l = mainLooper.load(std::memory_order_acquire)) ALooper_wake(l);
    }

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

// MainActivity.yrWake(파일 고르기가 끝남, Java UI·일꾼 스레드) — 잠든 대기 루프를 깨워 다음 pollEvents 가 결과를 꺼내게(spec-49 EL).
extern "C" JNIEXPORT void JNICALL Java_onart_yermplus_MainActivity_yrWake(JNIEnv*, jclass){
    yr::detail::wakeNextTick(yr::WakeReason::ENGINE);
    yr::detail::signalWindowEvents();
}
