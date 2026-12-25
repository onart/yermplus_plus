#include "yr_gui.h"
#include "yr_gui_internal.h"
#include "yr_hangul_composer.h"
#include "yr_window_mode.h"
#include "../../externals/glfw/include/GLFW/glfw3.h"
#include "../core/yr_log.h"
#include "../core/yr_frame_stats.h"
#include "../core/yr_app.h"
#include "../core/yr_wake_signal.h"
#include "../core/yr_mutex.h"
#include <cstdint>
#include <cstdio>
#include <atomic>
#include <thread>
#include <future>
#include "../core/yr_function.h"
#include "../core/yr_array.h"
#include "../core/yr_mpsc_queue.h"
#include "../core/yr_string.h"
#include <string>
#include "../core/yr_algorithm.h"
#include <iterator>
#include <filesystem>

// PC (windows, linux) 구현. CMake 가 이 파일만 고르므로, 다른 플랫폼으로 새어 들어오면
// 링크 단계가 아니라 여기서 바로 걸립니다.
#if !(defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX))
#   error "yr_gui_pc.cpp 은 PC (windows, linux) 전용입니다. src/gui/sources.cmake 의 플랫폼 선택을 확인하십시오."
#endif

// ---- 스레드 구조 ----------------------------------------------------------------------------
//
// windows 는 **전용 이벤트 스레드**가 GLFW 를 맡습니다(glfwInit, 창 생성·파괴, glfwWaitEvents).
// Windows 메시지는 창을 만든 스레드로 오고, 창을 끌거나 크기를 바꾸는 동안은 시스템의 모달 루프가
// 그 스레드를 붙잡기 때문에, tick 과 같은 스레드에 두면 그동안 tick 이 멈춥니다.
//
//   [이벤트 스레드]  콜백 → A 에 레코드 추가 (락 없음)
//                    glfwWaitEvents 가 돌아오면 → lock{ B 뒤에 A 를 옮겨 붙임 } → A 비움
//   [메인 스레드]    pollEvents → lock{ swap(B, C) } → C 를 처리(창 상태 반영 등) → C 비움
//
// 메인 스레드가 GLFW 에 시킬 일(창 생성·파괴, 종료)은 반대 방향 명령으로 넘기고 끝날 때까지 기다립니다
// (glfwPostEmptyEvent 로 깨움). linux 는 스레드 없이 같은 레코드 경로를 씁니다(pollEvents 가
// glfwPollEvents 후 A 를 바로 처리).
//
// 마우스 이동·키 등은 하나하나 쌓고, 창 크기는 **최신 하나만** 넘깁니다(이벤트 스레드가 창별로 들고
// 있다가 넘길 때 바뀐 것만 레코드 하나로).

namespace yr {

    struct WindowValue;

    /// 이벤트 레코드. 종류 1바이트 + 창 + 내용(유니언). 한 벡터에 같은 크기로 들어갑니다.
    /// DROP 만 경로를 소유하므로 이동만 됩니다.
    struct WindowEvent{
        enum class Type : uint8_t { KEY, TEXT, MOUSE_BUTTON, MOUSE_POS, SCROLL, FOCUS, MINIMIZE, CLOSE, DROP, SIZE, POS, MAXIMIZE, REFRESH };
        Type type;
        WindowValue* window;
        union Payload{
            struct { int key, scancode, action, modifiers; } key;
            uint32_t codepoint;             // TEXT
            struct { int button, action, modifiers; } mouseButton;
            struct { double x, y; } mousePos;
            struct { double x, y; } scroll;
            bool on;                        // FOCUS, MINIMIZE, MAXIMIZE
            struct { int x, y; } pos;       // POS. 창 내용 영역 왼쪽 위(화면 픽셀)
            struct { int width, height; } size;   // 프레임버퍼 크기
            std::filesystem::path* path;    // DROP. 소유(문자열 다루기용)
        } payload;

        WindowEvent(Type t, WindowValue* w) : type(t), window(w), payload{} {}
        WindowEvent(WindowEvent&& o) noexcept : type(o.type), window(o.window), payload(o.payload) {
            if(type == Type::DROP) o.payload.path = nullptr;
        }
        WindowEvent& operator=(WindowEvent&& o) noexcept {
            if(this != &o){
                release();
                type = o.type;
                window = o.window;
                payload = o.payload;
                if(type == Type::DROP) o.payload.path = nullptr;
            }
            return *this;
        }
        WindowEvent(const WindowEvent&) = delete;
        WindowEvent& operator=(const WindowEvent&) = delete;
        ~WindowEvent(){ release(); }
    private:
        void release(){
            if(type == Type::DROP){ delete payload.path; payload.path = nullptr; }
        }
    };

    /// 손조합 창의 조합기(spec-08a P6). 메인 스레드(dispatch·cancelComposition)에서만 씁니다.
    struct HandComposition{
        detail::HangulComposer composer;
        Array<char32_t> committed;   // 조합기가 낸 확정(publish 가 비움)
        /// 확정을 문자로 내고 조합 중 음절을 입력 상태에 맞춥니다.
        void publish(detail::InputState& s){
            for(char32_t c : committed) detail::inputText(s, c);
            committed.clear();
            const char32_t c = composer.composing();
            detail::inputComposition(s, &c, c ? 1 : 0, c ? 1 : 0);
        }
    };

    struct WindowValue{
        GLFWwindow* handle{};
        // ---- 메인 스레드 사본. 레코드를 처리하며 갱신 ----
        int width = 0, height = 0;   // 프레임버퍼 크기
        bool active = false;
        bool minimized = false;
        bool closed = false;
        // ---- 창 꼴(spec-18 Y). 위치·최대화는 레코드로(이벤트 차례대로 — 커서와 맞게), 테두리·전체 화면은 메인 스레드가 바꿀 때 ----
        int posX = 0, posY = 0;
        bool positionable = false;   // 위치를 얻고 놓을 수 있는 창 시스템인지(Wayland 는 false). 만들 때 정함
        bool decorated = true;
        bool maximized = false;
        detail::FullscreenRestore fullscreen;
        detail::WindowGfx gfx{};
        detail::InputState input;
        bool handComposition = false;   // 만들 때 정하고 바뀌지 않음
        CursorShape cursor = CursorShape::ARROW;   // 메인 스레드(setCursor 가 놓은 값)
        HandComposition hand;
        // ---- 이벤트 스레드 전용. 최신값만 넘기는 것 ----
        int pendingWidth = 0, pendingHeight = 0;
        bool sizeDirty = false;

        inline static uint32_t GLFWinstances = 0;   // 메인 스레드
        inline static GUIConfig config{};
    };

    static WindowValue* mainWindowH = nullptr;

    namespace {
        Array<WindowEvent> eventsA;   // 이벤트 스레드만
        MpscQueue<WindowEvent> eventsB;   // 공유(이벤트 스레드가 넣고 메인 스레드가 꺼냄)
        Array<WindowEvent> eventsC;   // 메인 스레드만
        Array<WindowValue*> liveWindows;   // 이벤트 스레드가 아는 창(크기 최신값 넘김용)
        Array<WindowValue*> openWindows;   // 메인 스레드가 아는 창(클립보드 요청을 창마다 채움)
        GLFWcursor* cursorCache[size_t(CursorShape::COUNT)] = {};   // 이벤트 스레드만. 새로 glfwInit 할 때 비움(glfwTerminate 가 커서를 부숨)

        inline void logGLFWError(const char* desc){
            const char* err{};
            glfwGetError(&err);
            if(!err) err = "unknown error";
            LOGRAW(desc, ':', err);
        }

        /// 최신값만 넘기는 것들을 A 에 레코드로 옮깁니다. 이벤트 스레드에서.
        void queueLatest(){
            for(WindowValue* v : liveWindows){
                if(!v->sizeDirty) continue;
                WindowEvent& e = eventsA.emplaceBack(WindowEvent::Type::SIZE, v);
                e.payload.size = { v->pendingWidth, v->pendingHeight };
                v->sizeDirty = false;
            }
        }

#if defined(YR_PLATFORM_WINDOWS)
        // ---- 이벤트 스레드와 반대 방향 명령 ----
        std::thread guiThread;
        std::thread::id guiThreadId;
        MpscQueue<Function<void()>> commands;   // 메인 스레드가 넣고 이벤트 스레드가 꺼냄
        WakeSignal eventSignal;   // 이벤트 스레드가 B 에 넣었을 때·Context::wake 가 메인(waitWindowEvents)을 깨움(spec-49 EL)
        bool stopping = false;   // 이벤트 스레드만 읽고 씀(명령 안에서 세움)

        void runCommands(){
            Array<Function<void()>> todo;
            commands.drain(&todo);
            for(auto& f : todo) f();
        }

        void guiThreadMain(std::promise<bool>* ready){
            yr::fill(cursorCache, cursorCache + sizeof(cursorCache) / sizeof(cursorCache[0]), nullptr);
            if(!glfwInit()){
                LOGHERE;
                logGLFWError("Failed to initialize GLFW");
                ready->set_value(false);
                return;
            }
            ready->set_value(true);
            for(;;){
                runCommands();
                if(stopping) break;
                // 넘기기는 기다리기 전에: 명령(setPosition 등)이 바로 낸 레코드도 다음 이벤트를 기다리지 않고 넘어갑니다.
                queueLatest();
                const bool any = !eventsA.empty();
                for(WindowEvent& e : eventsA) eventsB.push(std::move(e));
                eventsA.clear();
                if(any) eventSignal.signal();   // 잠든 메인(대기 꼴, spec-49 EL)을 깨움
                glfwWaitEvents();
            }
            glfwTerminate();
        }

        bool startGuiThread(){
            if(guiThread.joinable()) return true;
            stopping = false;
            std::promise<bool> ready;
            auto ok = ready.get_future();
            guiThread = std::thread(guiThreadMain, &ready);
            guiThreadId = guiThread.get_id();
            if(ok.get()) return true;
            guiThread.join();
            return false;
        }

        /// f 를 이벤트 스레드에서 돌리고 끝날 때까지 기다립니다.
        template<class F> auto onGuiThread(F&& f) -> decltype(f()) {
            using R = decltype(f());
            std::packaged_task<R()> task(std::forward<F>(f));
            auto result = task.get_future();
            commands.push(Function<void()>([&task]{ task(); }));
            glfwPostEmptyEvent();
            return result.get();
        }

        void stopGuiThread(){
            if(!guiThread.joinable()) return;
            onGuiThread([]{ stopping = true; });
            guiThread.join();
        }
#else
        template<class F> auto onGuiThread(F&& f) -> decltype(f()) { return f(); }
#endif
    }

    // ---- GLFW 콜백. 이벤트 스레드(linux 는 메인 스레드)에서 A 에 쌓기만 합니다 -----------------
    static WindowValue* valueOf(GLFWwindow* p){ return (WindowValue*)glfwGetWindowUserPointer(p); }

    static void framebufferSizeCallback(GLFWwindow* p, int w, int h){
        WindowValue* v = valueOf(p);
        v->pendingWidth = w;
        v->pendingHeight = h;
        v->sizeDirty = true;
    }

    static void keyCallback(GLFWwindow* p, int key, int scancode, int action, int modifiers){
        eventsA.emplaceBack(WindowEvent::Type::KEY, valueOf(p)).payload.key = { key, scancode, action, modifiers };
    }

    static void charCallback(GLFWwindow* p, unsigned int codepoint){
        eventsA.emplaceBack(WindowEvent::Type::TEXT, valueOf(p)).payload.codepoint = codepoint;
    }

    static void mouseButtonCallback(GLFWwindow* p, int button, int action, int modifiers){
        eventsA.emplaceBack(WindowEvent::Type::MOUSE_BUTTON, valueOf(p)).payload.mouseButton = { button, action, modifiers };
    }

    static void mousePosCallback(GLFWwindow* p, double x, double y){
        eventsA.emplaceBack(WindowEvent::Type::MOUSE_POS, valueOf(p)).payload.mousePos = { x, y };
    }

    static void scrollCallback(GLFWwindow* p, double x, double y){
        eventsA.emplaceBack(WindowEvent::Type::SCROLL, valueOf(p)).payload.scroll = { x, y };
    }

    static void windowFocusCallback(GLFWwindow* p, int focused){
        eventsA.emplaceBack(WindowEvent::Type::FOCUS, valueOf(p)).payload.on = focused != 0;
    }

    static void windowMinimizedCallback(GLFWwindow* p, int minimized){
        eventsA.emplaceBack(WindowEvent::Type::MINIMIZE, valueOf(p)).payload.on = minimized != 0;
    }

    static void windowPosCallback(GLFWwindow* p, int x, int y){
        eventsA.emplaceBack(WindowEvent::Type::POS, valueOf(p)).payload.pos = { x, y };
    }

    static void windowMaximizeCallback(GLFWwindow* p, int maximized){
        eventsA.emplaceBack(WindowEvent::Type::MAXIMIZE, valueOf(p)).payload.on = maximized != 0;
    }

    static void windowRefreshCallback(GLFWwindow* p){
        eventsA.emplaceBack(WindowEvent::Type::REFRESH, valueOf(p));
    }

    static void windowCloseCallback(GLFWwindow* p){
        eventsA.emplaceBack(WindowEvent::Type::CLOSE, valueOf(p));
    }

    static void dropCallback(GLFWwindow* p, int count, const char** paths){
        for(int i = 0; i < count; ++i){
            eventsA.emplaceBack(WindowEvent::Type::DROP, valueOf(p)).payload.path = new std::filesystem::path(std::filesystem::u8path(paths[i]));
        }
    }

    /// lo <= v <= hi 를 비교 하나로. 부호 없는 뺄셈이라 v 가 lo 보다 작으면 큰 수가 되어 걸러집니다. lo <= hi 여야 합니다.
    static inline bool inRange(int v, int lo, int hi){
        return unsigned(v) - unsigned(lo) <= unsigned(hi) - unsigned(lo);
    }

    /// GLFW 키 → 공통 키. 모르는 키는 Key::COUNT.
    static Key mapKey(int k){
        if(inRange(k, GLFW_KEY_A, GLFW_KEY_Z)) return Key(int(Key::A) + (k - GLFW_KEY_A));
        if(inRange(k, GLFW_KEY_0, GLFW_KEY_9)) return Key(int(Key::D0) + (k - GLFW_KEY_0));
        if(inRange(k, GLFW_KEY_F1, GLFW_KEY_F24)) return Key(int(Key::F1) + (k - GLFW_KEY_F1));
        if(inRange(k, GLFW_KEY_KP_0, GLFW_KEY_KP_9)) return Key(int(Key::NUMPAD_0) + (k - GLFW_KEY_KP_0));
        switch(k){
            case GLFW_KEY_SPACE: return Key::SPACE;
            case GLFW_KEY_APOSTROPHE: return Key::APOSTROPHE;
            case GLFW_KEY_COMMA: return Key::COMMA;
            case GLFW_KEY_MINUS: return Key::MINUS;
            case GLFW_KEY_PERIOD: return Key::PERIOD;
            case GLFW_KEY_SLASH: return Key::SLASH;
            case GLFW_KEY_SEMICOLON: return Key::SEMICOLON;
            case GLFW_KEY_EQUAL: return Key::EQUAL;
            case GLFW_KEY_LEFT_BRACKET: return Key::LEFT_BRACKET;
            case GLFW_KEY_BACKSLASH: return Key::BACKSLASH;
            case GLFW_KEY_RIGHT_BRACKET: return Key::RIGHT_BRACKET;
            case GLFW_KEY_GRAVE_ACCENT: return Key::GRAVE;
            case GLFW_KEY_ESCAPE: return Key::ESCAPE;
            case GLFW_KEY_ENTER: return Key::ENTER;
            case GLFW_KEY_TAB: return Key::TAB;
            case GLFW_KEY_BACKSPACE: return Key::BACKSPACE;
            case GLFW_KEY_INSERT: return Key::INSERT;
            case GLFW_KEY_DELETE: return Key::DEL;
            case GLFW_KEY_RIGHT: return Key::RIGHT;
            case GLFW_KEY_LEFT: return Key::LEFT;
            case GLFW_KEY_DOWN: return Key::DOWN;
            case GLFW_KEY_UP: return Key::UP;
            case GLFW_KEY_PAGE_UP: return Key::PAGE_UP;
            case GLFW_KEY_PAGE_DOWN: return Key::PAGE_DOWN;
            case GLFW_KEY_HOME: return Key::HOME;
            case GLFW_KEY_END: return Key::END;
            case GLFW_KEY_CAPS_LOCK: return Key::CAPS_LOCK;
            case GLFW_KEY_SCROLL_LOCK: return Key::SCROLL_LOCK;
            case GLFW_KEY_NUM_LOCK: return Key::NUM_LOCK;
            case GLFW_KEY_PRINT_SCREEN: return Key::PRINT_SCREEN;
            case GLFW_KEY_PAUSE: return Key::PAUSE;
            case GLFW_KEY_MENU: return Key::MENU;
            case GLFW_KEY_KP_DECIMAL: return Key::NUMPAD_DECIMAL;
            case GLFW_KEY_KP_DIVIDE: return Key::NUMPAD_DIVIDE;
            case GLFW_KEY_KP_MULTIPLY: return Key::NUMPAD_MULTIPLY;
            case GLFW_KEY_KP_SUBTRACT: return Key::NUMPAD_SUBTRACT;
            case GLFW_KEY_KP_ADD: return Key::NUMPAD_ADD;
            case GLFW_KEY_KP_ENTER: return Key::NUMPAD_ENTER;
            case GLFW_KEY_KP_EQUAL: return Key::NUMPAD_EQUAL;
            case GLFW_KEY_LEFT_SHIFT: return Key::LEFT_SHIFT;
            case GLFW_KEY_LEFT_CONTROL: return Key::LEFT_CONTROL;
            case GLFW_KEY_LEFT_ALT: return Key::LEFT_ALT;
            case GLFW_KEY_LEFT_SUPER: return Key::LEFT_SUPER;
            case GLFW_KEY_RIGHT_SHIFT: return Key::RIGHT_SHIFT;
            case GLFW_KEY_RIGHT_CONTROL: return Key::RIGHT_CONTROL;
            case GLFW_KEY_RIGHT_ALT: return Key::RIGHT_ALT;
            case GLFW_KEY_RIGHT_SUPER: return Key::RIGHT_SUPER;
            default: return Key::COUNT;
        }
    }

    /// 메인 스레드에서 레코드 하나를 처리합니다. 창 상태는 메인 스레드 사본에, 입력은 창의 입력 상태에 반영합니다.
    /// 포커스를 잃을 때 눌려 있던 키·버튼의 떼기는 GLFW 가 직접 만들어 보내므로 따로 하지 않습니다.
    static void dispatch(const WindowEvent& e){
        WindowValue* v = e.window;
        // 깬 원인(spec-49 EL): 크기·노출·최소화에서 돌아옴은 반드시 한 장(WINDOW), 그 밖은 INPUT
        const bool redraw = e.type == WindowEvent::Type::SIZE || e.type == WindowEvent::Type::REFRESH
                            || (e.type == WindowEvent::Type::MINIMIZE && !e.payload.on);
        detail::addWakeReason(redraw ? WakeReason::WINDOW : WakeReason::INPUT);
        switch(e.type){
            case WindowEvent::Type::SIZE:
                v->width = e.payload.size.width;
                v->height = e.payload.size.height;
                detail::notifyResize(v->input, v->width, v->height);
                break;
            case WindowEvent::Type::FOCUS:
                v->active = e.payload.on;
                if(v->handComposition && !e.payload.on){
                    // 창이 초점을 잃으면 조합 중 음절을 확정(OS IME 와 같은 꼴)
                    v->hand.composer.flush(&v->hand.committed);
                    v->hand.publish(v->input);
                }
                LOGWITH((uint64_t)v->handle, "focus", e.payload.on);
                break;
            case WindowEvent::Type::MINIMIZE:
                v->minimized = e.payload.on;
                LOGWITH((uint64_t)v->handle, "minimized", e.payload.on);
                break;
            case WindowEvent::Type::CLOSE:
                v->closed = true;
                break;
            case WindowEvent::Type::POS:
                v->posX = e.payload.pos.x;
                v->posY = e.payload.pos.y;
                break;
            case WindowEvent::Type::MAXIMIZE:
                v->maximized = e.payload.on;
                break;
            case WindowEvent::Type::REFRESH:   // 노출 — 원인만(위)
                break;
            case WindowEvent::Type::KEY:{
                const int action = e.payload.key.action, glfwKey = e.payload.key.key, mods = e.payload.key.modifiers;
                const Key key = mapKey(glfwKey);
                if(v->input.realInputBlocked) break;   // 실제 입력 막기(spec-42 IG-0) — 손조합기·한/영 상태도 건드리지 않음
                if(v->handComposition && action != GLFW_RELEASE){
                    // 손조합(spec-08a P6). 한/영 키는 GLFW 가 키로 주지 않아 스캔코드로 봅니다(Windows LANG1 0xF2 계열 — 드라이버에 따라
                    // 오른쪽 Alt 로 오기도 함, linux X11 은 키코드 130).
#if defined(YR_PLATFORM_WINDOWS)
                    const int sc = e.payload.key.scancode;
                    const bool hangulKey = glfwKey == GLFW_KEY_UNKNOWN && (sc == 0x1F2 || sc == 0xF2 || sc == 0x172 || sc == 0x72);
#else
                    const bool hangulKey = glfwKey == GLFW_KEY_UNKNOWN && e.payload.key.scancode == 130;
#endif
                    HandComposition& hand = v->hand;
                    const bool chord = (mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER)) != 0;
                    if((key == Key::RIGHT_ALT || hangulKey) && action == GLFW_PRESS){
                        hand.composer.flush(&hand.committed);
                        hand.publish(v->input);
                        v->input.hangulMode = !v->input.hangulMode;
                    }
                    else if(v->input.hangulMode && !chord && inRange(glfwKey, GLFW_KEY_A, GLFW_KEY_Z)){
                        // 글쇠는 조합기로(문자 콜백의 라틴 글자는 TEXT 에서 버림). 키 입력도 그대로 냅니다(입력칸은 글쇠 키를 쓰지 않음).
                        hand.composer.key(char('a' + (glfwKey - GLFW_KEY_A)), (mods & GLFW_MOD_SHIFT) != 0, &hand.committed);
                        hand.publish(v->input);
                    }
                    else if(key == Key::BACKSPACE && !chord && hand.composer.backspace()){
                        hand.publish(v->input);
                        break;   // 조합 중 낱자를 지웠으면 백스페이스 키는 내지 않음(확정 글을 지우지 않게)
                    }
                    else if(key != Key::LEFT_SHIFT && key != Key::RIGHT_SHIFT && key != Key::LEFT_CONTROL && key != Key::RIGHT_CONTROL
                            && key != Key::LEFT_ALT && key != Key::LEFT_SUPER && key != Key::RIGHT_SUPER && key != Key::CAPS_LOCK
                            && key != Key::NUM_LOCK && key != Key::SCROLL_LOCK){
                        // 자모 아닌 키(공백·숫자·Enter·방향 키·Ctrl 조합 등): 조합 중 음절을 먼저 확정 → 그 키(textIndex 가 확정 뒤를 가리킴)
                        hand.composer.flush(&hand.committed);
                        hand.publish(v->input);
                    }
                }
                if(action == GLFW_REPEAT) detail::inputKeyRepeat(v->input, key);
                else detail::inputKey(v->input, key, action == GLFW_PRESS);
                break;
            }
            case WindowEvent::Type::TEXT:{
                const uint32_t c = e.payload.codepoint;
                // 한글 입력 중의 라틴 글자는 글쇠가 조합기로 갔으므로 버림
                if(v->handComposition && v->input.hangulMode && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) break;
                detail::inputText(v->input, char32_t(c));
                break;
            }
            case WindowEvent::Type::MOUSE_BUTTON:
                // GLFW 의 4, 5 번 버튼(0 부터 3, 4)이 뒤로·앞으로
                if(e.payload.mouseButton.button < int(MouseButton::COUNT)){
                    detail::inputMouseButton(v->input, MouseButton(e.payload.mouseButton.button), e.payload.mouseButton.action == GLFW_PRESS);
                }
                break;
            case WindowEvent::Type::MOUSE_POS:
                detail::inputCursor(v->input, vec2{ float(e.payload.mousePos.x), float(e.payload.mousePos.y) });
                break;
            case WindowEvent::Type::SCROLL:
                // GLFW 의 x 는 왼쪽이 +(macOS·X11 에 맞춤). 공통 규약(오른쪽 +)으로 뒤집습니다.
                detail::inputScroll(v->input, vec2{ float(-e.payload.scroll.x), float(e.payload.scroll.y) });
                break;
            case WindowEvent::Type::DROP: {
                const std::string u8 = e.payload.path->u8string();
                LOGWITH((uint64_t)v->handle, "drop", StringView(u8.data(), u8.size()));
                v->input.droppedFiles.pushBack(String(u8.data(), u8.size()));
                break;
            }
        }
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
    }

    static void detachImeContext(GLFWwindow* window);   // 파일 끝(Windows 네이티브 헤더 뒤)
    static GLFWcursor* createCursor(CursorShape shape);  // 파일 끝(Windows 네이티브 헤더 뒤)
    /// 파일 고르기 대화상자 하나(이벤트 스레드). 열기면 고른 파일을 opened·name(표시 이름)에 읽고, 저장이면 req.data 를 씁니다.
    /// 취소·실패면 false. linux 는 지원하지 않아 늘 false.
    static bool fileDialog(GLFWwindow* window, const detail::InputState::FileRequest& req, Array<uint8_t>* opened, String* name);   // 파일 끝

    /// GLFW 스레드에서 창을 만듭니다. 실패하면 nullptr.
    static WindowValue* createOnGuiThread(const WindowCreationOptions& options){
        glfwWindowHint(GLFW_DECORATED, options.decorated);
        glfwWindowHint(GLFW_RESIZABLE, options.resizable);
        glfwWindowHint(GLFW_VISIBLE, false);

#if defined(YR_USE_VULKAN) || defined(YR_USE_D3D11) || defined(YR_USE_D3D12)
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
#elif defined(YR_USE_GL3)
        glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_API);
        glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, 1);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        // GL 4.6 core(spec-04e). 못 만들면 낮추지 않고 창 생성이 실패합니다. 화면 패스는 노드가 만든 FBO 에 그린 뒤
        // 기본 프레임버퍼로 옮기므로(yr_gfx_gl.cpp) 기본 프레임버퍼에는 깊이·스텐실을 두지 않습니다.
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
        glfwWindowHint(GLFW_DEPTH_BITS, 0);
        glfwWindowHint(GLFW_STENCIL_BITS, 0);
#   ifndef NDEBUG
        glfwWindowHint(GLFW_OPENGL_DEBUG_CONTEXT, 1);   // GL_KHR_debug 메시지(yr_gfx_gl.cpp 가 로그로 옮김)
#   endif
#else
#error "unexpected preprocess time branch"
#endif
#if defined(YR_USE_GL3)
        // 두 번째 창부터는 메인 창 컨텍스트와 리소스를 나눕니다(그리기는 메인 창 컨텍스트에서 하고, 다른 창은 표시할 때만 씀).
        GLFWwindow* share = mainWindowH ? mainWindowH->handle : nullptr;
#else
        GLFWwindow* share = nullptr;
#endif
        GLFWwindow* window = glfwCreateWindow(options.width, options.height, options.titleu8, nullptr, share);
        if(!window){
            LOGHERE;
            logGLFWError("Failed to create GLFW window");
            return nullptr;
        }
        WindowValue* v = new WindowValue;
        v->handle = window;
        v->handComposition = options.handComposition;
        v->decorated = options.decorated;
        if(options.handComposition) detachImeContext(window);
        // 위치: 얻기가 창 시스템 오류면(Wayland) 위치를 다루지 않는 창입니다. 보이기 전에 놓아 자리가 튀지 않게 합니다.
        glfwGetError(nullptr);
        glfwGetWindowPos(window, &v->posX, &v->posY);
        v->positionable = glfwGetError(nullptr) == GLFW_NO_ERROR;
        if(v->positionable && options.positioned){
            glfwSetWindowPos(window, options.x, options.y);
            glfwGetWindowPos(window, &v->posX, &v->posY);
        }
        glfwGetFramebufferSize(window, &v->width, &v->height);   // 첫 크기는 레코드 없이 바로(메인 스레드가 기다리는 중)
        glfwSetWindowUserPointer(window, v);
        glfwSetFramebufferSizeCallback(window, framebufferSizeCallback);
        glfwSetKeyCallback(window, keyCallback);
        glfwSetCharCallback(window, charCallback);
        glfwSetMouseButtonCallback(window, mouseButtonCallback);
        glfwSetCursorPosCallback(window, mousePosCallback);
        glfwSetScrollCallback(window, scrollCallback);
        glfwSetWindowFocusCallback(window, windowFocusCallback);
        glfwSetWindowIconifyCallback(window, windowMinimizedCallback);
        glfwSetWindowPosCallback(window, windowPosCallback);
        glfwSetWindowMaximizeCallback(window, windowMaximizeCallback);
        glfwSetWindowCloseCallback(window, windowCloseCallback);
        glfwSetDropCallback(window, dropCallback);
        glfwSetWindowRefreshCallback(window, windowRefreshCallback);
        liveWindows.pushBack(v);
        if(!options.hidden) glfwShowWindow(window);   // 숨긴 창은 보이지 않고 포커스도 받지 않습니다(active false 로 시작)
        v->active = glfwGetWindowAttrib(window, GLFW_FOCUSED) != 0;   // 이후 변화는 FOCUS 레코드로
        return v;
    }

#if defined(YR_PLATFORM_LINUX)
    namespace {
        // 대기 루프(spec-49 EL): Context::wake 의 glfwPostEmptyEvent 는 아무 스레드에서나 되지만 GLFW 가 살아 있을 때만입니다.
        // 종료(glfwTerminate)와 겹치지 않게 잠금 아래에서 봅니다.
        Mutex glfwLiveMutex;
        bool glfwLive = false;   // glfwLiveMutex 아래
    }
#endif

    pWindow Window::create(const WindowCreationOptions& options){
#if defined(YR_PLATFORM_WINDOWS)
        if(!startGuiThread()) return pWindow(nullptr);
#else
        if(WindowValue::GLFWinstances == 0u) yr::fill(cursorCache, cursorCache + sizeof(cursorCache) / sizeof(cursorCache[0]), nullptr);
        if(!glfwInit()){
            LOGHERE;
            logGLFWError("Failed to initialize GLFW");
            return pWindow(nullptr);
        }
        {
            LockGuard<Mutex> lock(glfwLiveMutex);
            glfwLive = true;
        }
#endif
#if defined(YR_USE_GL3)
        // 새 창은 메인 창 컨텍스트와 리소스를 나누는데(createOnGuiThread), WGL 은 나눌 컨텍스트가 다른 스레드에 current 이면
        // 새 컨텍스트를 만들지 못합니다(실측: "WGL: Failed to create OpenGL context"). 만드는 동안만 이 스레드에서 뗍니다.
        GLFWwindow* current = glfwGetCurrentContext();
        if(current) glfwMakeContextCurrent(nullptr);
        WindowValue* v = onGuiThread([&]{ return createOnGuiThread(options); });
        if(current) glfwMakeContextCurrent(current);
#else
        WindowValue* v = onGuiThread([&]{ return createOnGuiThread(options); });
#endif
        if(!v){
            if(WindowValue::GLFWinstances == 0u){
#if defined(YR_PLATFORM_WINDOWS)
                stopGuiThread();
#else
                {
                    LockGuard<Mutex> lock(glfwLiveMutex);
                    glfwLive = false;
                }
                glfwTerminate();
#endif
            }
            return pWindow(nullptr);
        }
        WindowValue::GLFWinstances++;
        openWindows.pushBack(v);
        detail::notifyResize(v->input, v->width, v->height);   // 첫 크기는 기록만
        if(!mainWindowH) mainWindowH = v;
        return pWindow(v);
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
#if defined(YR_USE_GL3)
        // 다른 스레드에 current 인 컨텍스트의 창은 파괴할 수 없습니다(GLFW). 메인 스레드에서 먼저 뗍니다.
        if(glfwGetCurrentContext() == v->handle) glfwMakeContextCurrent(nullptr);
#endif
        // GLFW 쪽: 창을 부수고, 아직 넘기지 않은 이 창의 레코드와 최신값을 버립니다.
        onGuiThread([v]{
            glfwDestroyWindow(v->handle);
            liveWindows.erase(yr::removeIf(liveWindows.begin(), liveWindows.end(), [&](const auto& e_) { return e_ == v; }), liveWindows.end());
            eventsA.erase(yr::removeIf(eventsA.begin(), eventsA.end(), [v](const WindowEvent& e){ return e.window == v; }), eventsA.end());
        });
        // 메인 쪽: 넘어온 레코드에서도 이 창을 지웁니다. 큐에 있는 것은 C 뒤로 꺼내 함께 거릅니다(순서 그대로 — 다음 pollEvents 가 C 부터 처리).
        auto isV = [v](const WindowEvent& e){ return e.window == v; };
        eventsB.drain(&eventsC);
        eventsC.erase(yr::removeIf(eventsC.begin(), eventsC.end(), isV), eventsC.end());
        openWindows.erase(yr::removeIf(openWindows.begin(), openWindows.end(), [&](const auto& e_) { return e_ == v; }), openWindows.end());
        delete v;
        p = nullptr;
        if(--WindowValue::GLFWinstances == 0u){
#if defined(YR_PLATFORM_WINDOWS)
            stopGuiThread();
            Array<WindowEvent> dropped;
            eventsB.drain(&dropped);
#else
            {
                LockGuard<Mutex> lock(glfwLiveMutex);
                glfwLive = false;
            }
            glfwTerminate();
#endif
        }
    }

    bool Window::isValid() const {
        return p != nullptr;
    }

    bool Window::isHidden() const {
        return p && reinterpret_cast<WindowValue*>(p)->minimized;
    }

    bool Window::isFocused() const {
        return p && reinterpret_cast<WindowValue*>(p)->active;
    }

    Window& Window::getMainWindow(){
        static_assert(sizeof(Window) == sizeof(void*));
        return *reinterpret_cast<Window*>(&mainWindowH);
    }

    // ---- 대기 루프(spec-49 EL) ----
    // windows: 이벤트 스레드가 B 에 넣을 때·Context::wake 가 eventSignal 을 겁니다. 메인은 그것과 예정 시각을 함께 기다립니다.
    // linux: 스레드가 없어 glfwWaitEventsTimeout 이 곧 대기이고, Context::wake 는 glfwPostEmptyEvent 로 깨웁니다.
    // 둘 다 깨어나도 넘어온 것(레코드·쌓인 원인)이 없으면 다시 잡니다(이미 처리한 신호가 남아 있던 경우 등).
    void detail::waitWindowEvents(TimePoint until, bool timed){
        for(;;){
#if defined(YR_PLATFORM_WINDOWS)
            if(!eventsC.empty() || !eventsB.empty() || detail::wakePending()) return;
            if(!eventSignal.wait(until, timed)) return;   // 예정 시각
#else
            if(!eventsC.empty() || !eventsA.empty() || detail::wakePending()) return;
            if(timed){
                const Duration d = until - TimePoint::now();
                if(d <= Duration::zero()) return;   // 예정 시각
                glfwWaitEventsTimeout(double(d.nanoseconds()) * 1e-9);
            }
            else glfwWaitEvents();
            queueLatest();   // 크기 최신값도 레코드로(없으면 다시 잠)
#endif
        }
    }

    void detail::signalWindowEvents(){
#if defined(YR_PLATFORM_WINDOWS)
        eventSignal.signal();
#else
        LockGuard<Mutex> lock(glfwLiveMutex);
        if(glfwLive) glfwPostEmptyEvent();
#endif
    }

#define YR_WINDOW_VALUE reinterpret_cast<WindowValue*>(p)
    /// 모든 창의 이벤트를 한꺼번에 처리합니다(GLFW 가 창 구분 없이 받으므로). 반환은 이 창이 닫혔는가.
    bool Window::pollEvents(){
        if(!p) return true;
        if(YR_WINDOW_VALUE->closed){
            return true;
        }
#if defined(YR_PLATFORM_WINDOWS)
        eventsB.drain(&eventsC);
#else
        glfwPollEvents();
        queueLatest();
        for(WindowEvent& e : eventsA) eventsC.pushBack(std::move(e));
        eventsA.clear();
#endif
        detail::beginInputFrame();
        for(const WindowEvent& e : eventsC) dispatch(e);
        eventsC.clear();
        // 합성 입력(spec-42 IG-0). OS 이벤트 뒤, 클립보드 읽기 전. 콜백이 창을 파괴할 수 있어 번호로 돕니다.
        for(size_t i = 0; i < openWindows.size(); ++i) detail::applyInjected(openWindows[i]->input);
        // 클립보드 요청. GLFW 의 클립보드는 GLFW 스레드에서만 부릅니다(windows 는 이벤트 스레드). 글은 요청이 있을 때 한 번만 읽습니다.
        // 콜백이 창을 파괴할 수 있어 번호로 돕니다(그때 밀려 건너뛴 창은 다음 pollEvents 에서 채움).
        for(size_t i = 0; i < openWindows.size(); ++i){
            WindowValue* w = openWindows[i];
            if(w->input.clipboardRequests.empty()) continue;
            String text = onGuiThread([w]{
                const char* c = glfwGetClipboardString(w->handle);
                String out = c ? c : "";
                glfwGetError(nullptr);   // 글이 없으면 GLFW_FORMAT_UNAVAILABLE 이 남음. 다음 오류 기록에 섞이지 않게 비움
                return out;
            });
            detail::deliverClipboard(w->input, text.cStr(), text.size());
        }
        // 파일 고르기. 창마다 맨 앞 요청 하나를 이벤트 스레드의 대화상자로 끝냅니다(닫힐 때까지 이 pollEvents 가 멈춤).
        // 콜백이 창을 파괴할 수 있어 클립보드처럼 번호로 돕니다.
        for(size_t i = 0; i < openWindows.size(); ++i){
            WindowValue* w = openWindows[i];
            if(w->input.fileRequests.empty()) continue;
            const detail::InputState::FileRequest& req = w->input.fileRequests[0];
            const bool save = req.save;
            Array<uint8_t> opened;
            String name;
            const bool ok = onGuiThread([w, &req, &opened, &name]{ return fileDialog(w->handle, req, &opened, &name); });
            if(save) detail::deliverSaveFile(w->input, ok);
            else if(ok) detail::deliverOpenFile(w->input, opened.data(), opened.size(), name.cStr());
            else detail::deliverOpenFile(w->input, nullptr, 0, "");
        }
        if(YR_WINDOW_VALUE->closed){
            return true;
        }
        return false;
    }

    void Window::close(){
        if(!p){
            LOGWITH("Invalid access");
            return;
        }
        YR_WINDOW_VALUE->closed = true;
        detail::wakeNextTick(WakeReason::WINDOW);   // 대기 꼴이면 자지 않고 다음 pollEvents 가 닫음을 봄(spec-49 EL)
    }

    void Window::setClipboardText(const char* textu8){
        if(!p || !textu8) return;
        GLFWwindow* h = YR_WINDOW_VALUE->handle;
        onGuiThread([h, textu8]{ glfwSetClipboardString(h, textu8); });   // GLFW 가 글을 복사합니다
    }

    // PC 는 물리 키보드뿐이라 할 일이 없습니다.
    void Window::showSoftKeyboard(){}
    void Window::hideSoftKeyboard(){}

    void Window::cancelComposition(){
        if(!p) return;
        YR_WINDOW_VALUE->hand.composer.reset();
        detail::clearComposition(YR_WINDOW_VALUE->input);
    }

    // 손조합은 후보 창이 없고, OS IME 창의 자리 잡기(IMM32)는 하지 않습니다(spec-08a Q5-1).
    void Window::setTextCaret(vec2, vec2){}
    void Window::setTextContext(const char32_t*, size_t, uint32_t, uint32_t){}

    // ---- 창 꼴(spec-18 Y). GLFW 호출은 이벤트 스레드에서(onGuiThread), 상태 판정도 그쪽의 실제 값으로 합니다 ----

    bool Window::getPosition(int* x, int* y) const {
        if(!p || !YR_WINDOW_VALUE->positionable){
            *x = 0;
            *y = 0;
            return false;
        }
        *x = YR_WINDOW_VALUE->posX;
        *y = YR_WINDOW_VALUE->posY;
        return true;
    }

    bool Window::setPosition(int x, int y){
        if(!p || !YR_WINDOW_VALUE->positionable || YR_WINDOW_VALUE->fullscreen.active()) return false;
        GLFWwindow* h = YR_WINDOW_VALUE->handle;
        return onGuiThread([h, x, y]{
            if(glfwGetWindowAttrib(h, GLFW_MAXIMIZED)) return false;
            glfwSetWindowPos(h, x, y);
            return true;
        });
    }

    void Window::getSize(int* width, int* height) const {
        *width = p ? YR_WINDOW_VALUE->width : 0;
        *height = p ? YR_WINDOW_VALUE->height : 0;
    }

    void Window::getSafeArea(int* x, int* y, int* width, int* height) const {
        *x = 0;
        *y = 0;
        getSize(width, height);
    }

    int Window::getSoftKeyboardHeight() const { return 0; }

    bool Window::setSize(int width, int height){
        if(!p || width <= 0 || height <= 0 || YR_WINDOW_VALUE->fullscreen.active()) return false;
        GLFWwindow* h = YR_WINDOW_VALUE->handle;
        return onGuiThread([h, width, height]{
            if(glfwGetWindowAttrib(h, GLFW_MAXIMIZED)) return false;
            glfwSetWindowSize(h, width, height);
            return true;
        });
    }

    bool Window::setRect(int x, int y, int width, int height){
        if(!p || !YR_WINDOW_VALUE->positionable || width <= 0 || height <= 0 || YR_WINDOW_VALUE->fullscreen.active()) return false;
        GLFWwindow* h = YR_WINDOW_VALUE->handle;
        return onGuiThread([h, x, y, width, height]{
            if(glfwGetWindowAttrib(h, GLFW_MAXIMIZED)) return false;
            glfwSetWindowPos(h, x, y);
            glfwSetWindowSize(h, width, height);
            return true;
        });
    }

    bool Window::setDecorated(bool decorated){
        if(!p || YR_WINDOW_VALUE->fullscreen.active()) return false;
        GLFWwindow* h = YR_WINDOW_VALUE->handle;
        const bool ok = onGuiThread([h, decorated]{
            if(glfwGetWindowAttrib(h, GLFW_MAXIMIZED)) return false;
            glfwSetWindowAttrib(h, GLFW_DECORATED, decorated ? GLFW_TRUE : GLFW_FALSE);
            return true;
        });
        if(ok) YR_WINDOW_VALUE->decorated = decorated;
        return ok;
    }

    bool Window::isDecorated() const {
        return p && YR_WINDOW_VALUE->decorated;
    }

    void Window::setCursor(CursorShape shape){
        if(!p || shape >= CursorShape::COUNT || YR_WINDOW_VALUE->cursor == shape) return;
        YR_WINDOW_VALUE->cursor = shape;
        GLFWwindow* h = YR_WINDOW_VALUE->handle;
        onGuiThread([h, shape]{
            GLFWcursor*& c = cursorCache[size_t(shape)];
            if(!c && shape != CursorShape::ARROW) c = createCursor(shape);
            glfwSetCursor(h, c);   // nullptr = 기본 화살표
        });
    }

    CursorShape Window::cursor() const {
        return p ? YR_WINDOW_VALUE->cursor : CursorShape::ARROW;
    }

    bool Window::minimize(){
        if(!p) return false;
        GLFWwindow* h = YR_WINDOW_VALUE->handle;
        onGuiThread([h]{ glfwIconifyWindow(h); });
        return true;
    }

    bool Window::maximize(){
        if(!p || YR_WINDOW_VALUE->fullscreen.active()) return false;
        GLFWwindow* h = YR_WINDOW_VALUE->handle;
        onGuiThread([h]{ glfwMaximizeWindow(h); });
        return true;
    }

    bool Window::restore(){
        if(!p) return false;
        GLFWwindow* h = YR_WINDOW_VALUE->handle;
        const bool fullscreen = YR_WINDOW_VALUE->fullscreen.active();
        return onGuiThread([h, fullscreen]{
            const bool iconified = glfwGetWindowAttrib(h, GLFW_ICONIFIED) != 0;
            if(!iconified && (fullscreen || !glfwGetWindowAttrib(h, GLFW_MAXIMIZED))) return false;
            glfwRestoreWindow(h);
            return true;
        });
    }

    bool Window::isMaximized() const {
        return p && YR_WINDOW_VALUE->maximized;
    }

    Array<MonitorInfo> Window::monitors(){
        if(WindowValue::GLFWinstances == 0u) return {};
        return onGuiThread([]{
            Array<MonitorInfo> out;
            int count = 0;
            GLFWmonitor** list = glfwGetMonitors(&count);
            GLFWmonitor* primary = glfwGetPrimaryMonitor();
            out.resize(size_t(count));
            for(int i = 0; i < count; ++i){
                MonitorInfo& m = out[size_t(i)];
                glfwGetMonitorPos(list[i], &m.x, &m.y);
                if(const GLFWvidmode* mode = glfwGetVideoMode(list[i])){
                    m.width = mode->width;
                    m.height = mode->height;
                }
                glfwGetMonitorWorkarea(list[i], &m.workX, &m.workY, &m.workWidth, &m.workHeight);
                glfwGetMonitorContentScale(list[i], &m.contentScale.x, &m.contentScale.y);
                m.primary = list[i] == primary;
                if(const char* name = glfwGetMonitorName(list[i])){
                    std::snprintf(m.nameu8, sizeof(m.nameu8), "%s", name);
                }
            }
            return out;
        });
    }

    int Window::monitorIndex() const {
        if(!p || !YR_WINDOW_VALUE->positionable) return -1;
        const Array<MonitorInfo> list = monitors();
        return pickMonitor(list.data(), list.size(), YR_WINDOW_VALUE->posX, YR_WINDOW_VALUE->posY, YR_WINDOW_VALUE->width, YR_WINDOW_VALUE->height);
    }

    bool Window::enterFullscreenWindow(const MonitorInfo& monitor){
        if(!p || !YR_WINDOW_VALUE->positionable || monitor.width <= 0 || monitor.height <= 0) return false;
        GLFWwindow* h = YR_WINDOW_VALUE->handle;
        detail::FullscreenRestore* fullscreen = &YR_WINDOW_VALUE->fullscreen;
        onGuiThread([h, fullscreen, &monitor]{
            if(glfwGetWindowAttrib(h, GLFW_ICONIFIED)) glfwRestoreWindow(h);
            if(!fullscreen->active()){
                // 처음 들어갈 때만 기억합니다. 최대화면 먼저 되돌려 보통 사각형을 얻습니다(나올 때 그 사각형에 놓고 다시 최대화).
                detail::FullscreenRestore::Placement now;
                now.maximized = glfwGetWindowAttrib(h, GLFW_MAXIMIZED) != 0;
                if(now.maximized) glfwRestoreWindow(h);
                glfwGetWindowPos(h, &now.x, &now.y);
                glfwGetWindowSize(h, &now.width, &now.height);
                now.decorated = glfwGetWindowAttrib(h, GLFW_DECORATED) != 0;
                fullscreen->enter(now);
                if(now.decorated) glfwSetWindowAttrib(h, GLFW_DECORATED, GLFW_FALSE);
            }
            glfwSetWindowPos(h, monitor.x, monitor.y);
            glfwSetWindowSize(h, monitor.width, monitor.height);
        });
        YR_WINDOW_VALUE->decorated = false;
        return true;
    }

    bool Window::exitFullscreenWindow(){
        if(!p) return false;
        detail::FullscreenRestore::Placement back;
        if(!YR_WINDOW_VALUE->fullscreen.exit(&back)) return false;
        GLFWwindow* h = YR_WINDOW_VALUE->handle;
        onGuiThread([h, &back]{
            if(glfwGetWindowAttrib(h, GLFW_ICONIFIED)) glfwRestoreWindow(h);
            if(back.decorated) glfwSetWindowAttrib(h, GLFW_DECORATED, GLFW_TRUE);
            glfwSetWindowPos(h, back.x, back.y);
            glfwSetWindowSize(h, back.width, back.height);
            if(back.maximized) glfwMaximizeWindow(h);
        });
        YR_WINDOW_VALUE->decorated = back.decorated;
        return true;
    }

    bool Window::isFullscreenWindow() const {
        return p && YR_WINDOW_VALUE->fullscreen.active();
    }

#if defined(YR_USE_GL3)
    // 컨텍스트를 current 로 두기·스왑 간격·스왑은 아무 스레드에서나 됩니다(GLFW).
    void Window::setMainThread(){
        if(!p) return;
        if(glfwGetCurrentContext() != YR_WINDOW_VALUE->handle) glfwMakeContextCurrent(YR_WINDOW_VALUE->handle);
    }

    void Window::glRefreshInterval(int count){
        glfwSwapInterval(count);
    }

    bool Window::glPresent(){
        if(!p) return true;
        detail::FrameWait wait;   // 프레임 통계의 대기(yr_frame_stats.h)
        glfwSwapBuffers(YR_WINDOW_VALUE->handle);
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
#   include <imm.h>
#   include <commdlg.h>
#endif

namespace yr {
    /// 손조합 창의 OS IME 를 끕니다(창의 IME 문맥을 뗌 — 조합 창·좌상단 창이 뜨지 않고 키는 라틴 글자로 옴). GLFW 스레드에서.
    /// linux 는 X 입력기를 끄는 길이 GLFW 에 없어 아무 일도 하지 않습니다(입력기가 한글이면 확정 글이 겹칠 수 있음 — 사용자 몫).
    static void detachImeContext(GLFWwindow* window){
#if defined(YR_PLATFORM_WINDOWS)
        if(!ImmAssociateContextEx(glfwGetWin32Window(window), nullptr, 0)) LOGWITH("ImmAssociateContextEx failed");
#else
        (void)window;
#endif
    }

    static bool fileDialog(GLFWwindow* window, const detail::InputState::FileRequest& req, Array<uint8_t>* opened, String* name){
#if defined(YR_PLATFORM_WINDOWS)
        // 거르개: 열기는 확장자 목록("png;jpg" → "*.png;*.jpg"), 저장은 제안 이름의 확장자. 둘 다 뒤에 "모든 파일". 이름·패턴 쌍을 \0 으로
        // 가르고 \0\0 으로 끝냅니다(OPENFILENAMEW.lpstrFilter).
        Array<wchar_t> filter;
        Array<wchar_t> pattern;
        const char* src = req.text.cStr();
        if(req.save){
            const char* dot = nullptr;
            for(const char* c = src; *c; ++c){
                if(*c == '.') dot = c;
                else if(*c == '/' || *c == '\\') dot = nullptr;
            }
            if(dot && dot[1]){
                pattern.pushBack(L'*');
                for(const char* c = dot; *c; ++c) pattern.pushBack(wchar_t(uint8_t(*c) < 0x80 ? *c : '_'));
            }
        }
        else{
            const char* c = src;
            while(*c){
                const char* e = c;
                while(*e && *e != ';') ++e;
                if(e != c){
                    if(!pattern.empty()) pattern.pushBack(L';');
                    pattern.pushBack(L'*');
                    pattern.pushBack(L'.');
                    for(const char* k = c; k != e; ++k) pattern.pushBack(wchar_t(uint8_t(*k) < 0x80 ? *k : '_'));
                }
                c = *e ? e + 1 : e;
            }
        }
        if(!pattern.empty()){
            for(wchar_t ch : pattern) filter.pushBack(ch);
            filter.pushBack(L'\0');
            for(wchar_t ch : pattern) filter.pushBack(ch);
            filter.pushBack(L'\0');
        }
        const wchar_t allFiles[] = L"*.*";
        for(int pass = 0; pass < 2; ++pass){
            for(const wchar_t* ch = allFiles; *ch; ++ch) filter.pushBack(*ch);
            filter.pushBack(L'\0');
        }
        filter.pushBack(L'\0');

        // 파일 이름 칸(긴 경로까지): 저장은 제안 이름으로 채워 둡니다.
        const DWORD pathCap = 32768;
        Array<wchar_t> path;
        path.resize(pathCap, L'\0');
        if(req.save && !req.text.empty()){
            const int n = MultiByteToWideChar(CP_UTF8, 0, src, int(req.text.size()), path.data(), int(pathCap - 1));
            path[size_t(n > 0 ? n : 0)] = L'\0';
        }
        // 저장 기본 확장자(점 없이): 사용자가 확장자 없이 이름을 치면 붙습니다.
        const wchar_t* defExt = nullptr;
        if(req.save && pattern.size() > 2){
            pattern.pushBack(L'\0');
            defExt = pattern.data() + 2;
        }

        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = window ? glfwGetWin32Window(window) : nullptr;
        ofn.lpstrFilter = filter.data();
        ofn.nFilterIndex = 1;
        ofn.lpstrFile = path.data();
        ofn.nMaxFile = pathCap;
        ofn.lpstrDefExt = defExt;
        ofn.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (req.save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
        const BOOL picked = req.save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
        if(!picked){
            const DWORD err = CommDlgExtendedError();
            if(err != 0) LOGWITH("파일 대화상자 실패:", unsigned(err));
            return false;
        }

        FILE* fp = nullptr;
        if(_wfopen_s(&fp, path.data(), req.save ? L"wb" : L"rb") != 0) fp = nullptr;
        if(!fp){
            LOGWITH(req.save ? "저장할 파일을 열지 못함" : "고른 파일을 열지 못함");
            return false;
        }
        bool ok = true;
        if(req.save){
            if(!req.data.empty() && std::fwrite(req.data.data(), 1, req.data.size(), fp) != req.data.size()) ok = false;
            if(std::fclose(fp) != 0) ok = false;
            if(!ok) LOGWITH("파일을 다 쓰지 못함");
            return ok;
        }
        if(_fseeki64(fp, 0, SEEK_END) != 0){ std::fclose(fp); LOGWITH("파일 크기를 알 수 없음"); return false; }
        const int64_t size = _ftelli64(fp);
        if(size < 0 || size > (int64_t(1) << 30) || _fseeki64(fp, 0, SEEK_SET) != 0){
            std::fclose(fp);
            LOGWITH("파일이 너무 크거나 크기를 알 수 없음:", size);
            return false;
        }
        opened->resize(size_t(size));
        if(size > 0 && std::fread(opened->data(), 1, size_t(size), fp) != size_t(size)) ok = false;
        std::fclose(fp);
        if(!ok){
            opened->clear();
            LOGWITH("파일을 다 읽지 못함");
            return false;
        }
        // 표시 이름 = 경로의 마지막 조각(UTF-16 → UTF-8).
        const wchar_t* base = path.data() + (ofn.nFileOffset < pathCap ? ofn.nFileOffset : 0);
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, base, -1, nullptr, 0, nullptr, nullptr);
        if(bytes > 1){
            String out(size_t(bytes - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, base, -1, out.data(), bytes, nullptr, nullptr);
            *name = std::move(out);
        }
        return true;
#else
        (void)window; (void)req; (void)opened; (void)name;
        LOGWITH("이 플랫폼(linux)은 파일 고르기를 지원하지 않음");
        return false;
#endif
    }

    /// 커서 하나를 만듭니다(이벤트 스레드). GLFW 3.3 표준 커서가 있는 모양은 그것을, 없는 넷(대각·MOVE·NOT_ALLOWED)은 windows 에서
    /// 시스템 커서(LoadCursor)의 그림을 RGBA 로 옮겨 glfwCreateCursor 로 — linux 는 가까운 표준 커서로 대신합니다. 실패하면 nullptr(화살표).
    static GLFWcursor* createCursor(CursorShape shape){
        switch(shape){
            case CursorShape::IBEAM: return glfwCreateStandardCursor(GLFW_IBEAM_CURSOR);
            case CursorShape::HAND: return glfwCreateStandardCursor(GLFW_HAND_CURSOR);
            case CursorShape::CROSSHAIR: return glfwCreateStandardCursor(GLFW_CROSSHAIR_CURSOR);
            case CursorShape::RESIZE_EW: return glfwCreateStandardCursor(GLFW_HRESIZE_CURSOR);
            case CursorShape::RESIZE_NS: return glfwCreateStandardCursor(GLFW_VRESIZE_CURSOR);
            default: break;
        }
#if defined(YR_PLATFORM_WINDOWS)
        LPCWSTR id = nullptr;
        switch(shape){
            case CursorShape::RESIZE_NWSE: id = MAKEINTRESOURCEW(32642); break;   // IDC_SIZENWSE (W 판 — UNICODE 정의와 무관하게)
            case CursorShape::RESIZE_NESW: id = MAKEINTRESOURCEW(32643); break;   // IDC_SIZENESW
            case CursorShape::MOVE: id = MAKEINTRESOURCEW(32646); break;   // IDC_SIZEALL
            case CursorShape::NOT_ALLOWED: id = MAKEINTRESOURCEW(32648); break;   // IDC_NO
            default: return nullptr;
        }
        HCURSOR sys = LoadCursorW(nullptr, id);   // 공유 커서(부수지 않음)
        ICONINFO info{};
        if(!sys || !GetIconInfo(sys, &info)) return nullptr;
        BITMAP bm{};
        GetObjectW(info.hbmColor ? info.hbmColor : info.hbmMask, sizeof(bm), &bm);
        const int w = bm.bmWidth;
        const int h = info.hbmColor ? bm.bmHeight : bm.bmHeight / 2;   // 흑백 커서의 마스크는 AND 위 + XOR 아래로 높이 두 배
        GLFWcursor* made = nullptr;
        if(w > 0 && h > 0){
            const size_t n = size_t(w) * size_t(h);
            HDC dc = GetDC(nullptr);
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            const int maskRows = info.hbmColor ? h : h * 2;
            Array<uint32_t> mask(size_t(w) * size_t(maskRows)), color;
            bi.bmiHeader.biHeight = -maskRows;   // 위에서 아래로
            const bool maskOk = GetDIBits(dc, info.hbmMask, 0, UINT(maskRows), mask.data(), &bi, DIB_RGB_COLORS) != 0;
            bool colorOk = false;
            if(info.hbmColor){
                color.resize(n);
                bi.bmiHeader.biHeight = -h;
                colorOk = GetDIBits(dc, info.hbmColor, 0, UINT(h), color.data(), &bi, DIB_RGB_COLORS) != 0;
            }
            ReleaseDC(nullptr, dc);
            if(maskOk && (colorOk || !info.hbmColor)){
                Array<unsigned char> rgba(n * 4);
                bool anyAlpha = false;
                for(size_t i = 0; colorOk && i < n; ++i) anyAlpha = anyAlpha || (color[i] >> 24) != 0;
                for(size_t i = 0; i < n; ++i){
                    const bool andBit = (mask[i] & 0xFFFFFFu) != 0;   // AND 가 흰 자리 = 바탕이 비침
                    uint32_t bgr;
                    unsigned a;
                    if(colorOk){
                        bgr = color[i] & 0xFFFFFFu;
                        a = anyAlpha ? (color[i] >> 24) : (andBit ? 0u : 255u);
                    }
                    else{
                        const bool xorBit = (mask[n + i] & 0xFFFFFFu) != 0;
                        // AND 0·XOR 0 = 검정, AND 0·XOR 1 = 흰, AND 1·XOR 0 = 투명, AND 1·XOR 1 = 뒤집기(검정으로 대신)
                        bgr = (!andBit && xorBit) ? 0xFFFFFFu : 0u;
                        a = (andBit && !xorBit) ? 0u : 255u;
                    }
                    rgba[i * 4 + 0] = (unsigned char)((bgr >> 16) & 0xFF);
                    rgba[i * 4 + 1] = (unsigned char)((bgr >> 8) & 0xFF);
                    rgba[i * 4 + 2] = (unsigned char)(bgr & 0xFF);
                    rgba[i * 4 + 3] = (unsigned char)a;
                }
                GLFWimage image{ w, h, rgba.data() };
                made = glfwCreateCursor(&image, int(info.xHotspot), int(info.yHotspot));
            }
        }
        if(info.hbmColor) DeleteObject(info.hbmColor);
        if(info.hbmMask) DeleteObject(info.hbmMask);
        if(!made) LOGWITH("cursor", int(shape), "not made (arrow instead)");
        return made;
#else
        if(shape == CursorShape::MOVE) return glfwCreateStandardCursor(GLFW_CROSSHAIR_CURSOR);
        return nullptr;   // 대각·NOT_ALLOWED 는 화살표
#endif
    }

    detail::NativeHandle detail::nativeHandle(const Window& w){
        NativeHandle h{};
        auto v = reinterpret_cast<WindowValue*>(WindowInternal::value(w));
        if(!v || !v->handle) return h;
        h.glfwWindow = v->handle;
        h.width = v->width;     // 메인 스레드 사본(레코드로 갱신)
        h.height = v->height;
        h.surfaceGeneration = 1;   // PC 는 창이 사는 동안 표면이 바뀌지 않습니다
#if defined(YR_PLATFORM_WINDOWS)
        h.hwnd = glfwGetWin32Window(v->handle);   // 아무 스레드에서나 됨(GLFW)
#endif
        return h;
    }

    detail::WindowGfx* detail::windowGfx(const Window& w){
        auto v = reinterpret_cast<WindowValue*>(WindowInternal::value(w));
        return v ? &v->gfx : nullptr;
    }

    detail::InputState* detail::inputState(const Window& w){
        auto v = reinterpret_cast<WindowValue*>(WindowInternal::value(w));
        return v ? &v->input : nullptr;
    }
}
