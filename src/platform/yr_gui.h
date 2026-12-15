#ifndef YR_GUI_H_
#define YR_GUI_H_

// 기본 GUI 루프의 공용 인터페이스.
//
// 헤더는 이 파일 하나이고, 구현만 플랫폼별로 나뉩니다.
//   yr_gui_pc.cpp      windows, linux
//   yr_gui_web.cpp     web (emscripten)
//   yr_gui_mobile.cpp  android
//
// 어느 파일이 컴파일될지는 src/platform/sources.cmake 가 YR_PLATFORM 을 보고 고릅니다.
// 세 구현 모두 이 헤더가 선언한 것을 전부 정의해야 합니다. 단 입력 질의(Window 의 isKeyDown 등)는
// 플랫폼 공통인 yr_input.cpp 가 정의하고, 플랫폼 구현은 상태 칸(detail::inputState)만 내줍니다.

#include <cstddef>
#include <cstdint>
#include "../core/yr_function.h"
#include "../core/yr_string.h"
#include "../core/yr_array.h"
#include "../core/yr_ticket_vector.h"
#include "../math/yr_math.h"

#if defined(YR_PLATFORM_ANDROID)
// <jni.h> 의 JavaVM·JNIEnv·jobject 와 같은 타입(앞 선언만 — 쓰는 쪽이 <jni.h> 를 넣음).
struct _JavaVM;
struct _JNIEnv;
class _jobject;
#endif

namespace yr {

    /// 플랫폼 공통 키 코드. 값이 0 부터 빈틈없이 이어져 상태 배열의 인덱스로 바로 씁니다.
    /// 물리 키 위치 기준입니다(배열이 다른 자판에서도 Key::Q 는 QWERTY 의 Q 자리).
    enum class Key : uint16_t {
        A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
        D0, D1, D2, D3, D4, D5, D6, D7, D8, D9,
        F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
        F13, F14, F15, F16, F17, F18, F19, F20, F21, F22, F23, F24,
        SPACE, APOSTROPHE, COMMA, MINUS, PERIOD, SLASH, SEMICOLON, EQUAL,
        LEFT_BRACKET, BACKSLASH, RIGHT_BRACKET, GRAVE,
        ESCAPE, ENTER, TAB, BACKSPACE, INSERT, DEL,   // DELETE 는 Windows.h 매크로와 겹침
        RIGHT, LEFT, DOWN, UP, PAGE_UP, PAGE_DOWN, HOME, END,
        CAPS_LOCK, SCROLL_LOCK, NUM_LOCK, PRINT_SCREEN, PAUSE, MENU,
        NUMPAD_0, NUMPAD_1, NUMPAD_2, NUMPAD_3, NUMPAD_4, NUMPAD_5, NUMPAD_6, NUMPAD_7, NUMPAD_8, NUMPAD_9,
        NUMPAD_DECIMAL, NUMPAD_DIVIDE, NUMPAD_MULTIPLY, NUMPAD_SUBTRACT, NUMPAD_ADD, NUMPAD_ENTER, NUMPAD_EQUAL,
        LEFT_SHIFT, LEFT_CONTROL, LEFT_ALT, LEFT_SUPER,
        RIGHT_SHIFT, RIGHT_CONTROL, RIGHT_ALT, RIGHT_SUPER,
        BACK,   // android 뒤로 가기
        COUNT
    };

    enum class MouseButton : uint8_t {
        LEFT, RIGHT, MIDDLE, BACK, FORWARD,
        COUNT
    };

    /// 마우스 커서 모양(Window::setCursor). OS 시스템 커서를 씁니다.
    enum class CursorShape : uint8_t {
        ARROW, IBEAM, HAND, CROSSHAIR,
        RESIZE_EW, RESIZE_NS,       // 좌우·상하 화살표(분할선·끌어 바꾸는 숫자 칸·창 가장자리)
        RESIZE_NWSE, RESIZE_NESW,   // 대각(창 모서리)
        MOVE,                       // 네 방향(끌어 옮기기)
        NOT_ALLOWED,                // 놓을 수 없음
        COUNT
    };

    /// 한 프레임 안에 들어온 키 입력 하나.
    struct KeyInput {
        Key key;
        bool down;
        /// 이 키 앞에 이번 프레임 frameTextInputs 에 들어온 문자 수. 키와 문자를 들어온 차례로 섞을 때 씁니다
        /// (손조합의 Enter 는 마지막 음절 확정 → Enter, android 의 고침은 지우기 → 문자).
        uint32_t textIndex = 0;
        /// 길게 눌러 생긴 OS 반복(down 은 true). 반복은 이 목록에만 들어가고 isKeyDown·isKeyDownNow·키 콜백은 보지 않습니다.
        /// 반복 속도는 OS 설정입니다.
        bool repeat = false;
    };

    /// 터치 하나. 창마다 고정 칸(MAX_TOUCHES)에 담기고, 같은 터치는 끝날 때까지 같은 칸에 있습니다.
    struct Touch {
        static constexpr int MAX_TOUCHES = 10;
        /// 터치가 시작될 때 엔진이 매기는 번호. 재사용하지 않습니다. 쓰인 적 없는 칸은 -1.
        int64_t id = -1;
        /// 창 왼쪽 위가 0,0, 단위는 픽셀.
        vec2 pos;
        /// 시작된 프레임 번호, 끝났으면 끝난 프레임 번호의 부호 반전. 멤버 함수로 읽는 편이 쉽습니다.
        int32_t frame = 0;
        bool isPressed() const;
        bool isPressedNow() const;
        bool isUpNow() const;
    };

    /// 합성 입력 사건 하나(spec-42 IG). Window::injectInput 으로 넣으면 다음 pollEvents 안에서 OS 이벤트와 같은 길로 들어가,
    /// 질의(isKeyDown 등)·frameKeyInputs·touches·frameTextInputs·콜백·UI 가 실제 입력과 구별하지 못합니다.
    /// 칸은 kind 가 쓰는 것만 읽습니다(나머지는 무시).
    struct InputEvent {
        enum class Kind : uint8_t {
            KEY_DOWN, KEY_UP,
            KEY_REPEAT,             // 길게 눌러 생긴 반복 하나(frameKeyInputs 에만 — KeyInput::repeat)
            MOUSE_DOWN, MOUSE_UP,
            CURSOR,                 // 커서를 pos 로(창 왼쪽 위 0,0, 픽셀)
            SCROLL,                 // pos 만큼 휠(눈금, y 위 +, x 오른쪽 +)
            TOUCH_DOWN, TOUCH_MOVE, TOUCH_UP,
            TEXT,                   // 확정 문자 하나(TextCallback 과 같은 거름)
        };
        Kind kind = Kind::KEY_DOWN;
        Key key = Key::A;                       // KEY_*
        MouseButton button = MouseButton::LEFT; // MOUSE_*
        /// TOUCH_*: 같은 터치 동안 같은 번호(0 이상 2^62 미만). 실제 터치의 플랫폼 번호와는 따로 셉니다.
        int64_t touchId = 0;
        vec2 pos = vec2(0.0f, 0.0f);            // CURSOR·SCROLL·TOUCH_*
        char32_t codepoint = 0;                 // TEXT
    };

    /// 키 콜백. 등록한 키가 눌리거나(down = true) 떼일 때 불립니다. 길게 눌러 생기는 반복은 오지 않습니다.
    using KeyCallback = Function<void(Key key, bool down)>;
    /// 창(프레임버퍼) 크기 콜백. 최소화 등으로 0 이 될 수 있습니다.
    using ResizeCallback = Function<void(int width, int height)>;
    /// 문자 콜백. 확정된 문자 하나(유니코드 코드 포인트)마다 불립니다. 제어 문자(U+0000~001F, U+007F~009F)와
    /// 서로게이트는 오지 않습니다(엔터·백스페이스·탭은 키 입력으로 봅니다). IME 조합 중인 글자도 오지 않습니다.
    using TextCallback = Function<void(char32_t codepoint)>;
    /// 클립보드 읽기 콜백. 글이 없거나 읽지 못했으면 빈 문자열입니다. 문자열은 콜백 동안만 유효합니다.
    using ClipboardCallback = Function<void(const char* textu8, size_t length)>;
    /// 파일 열기 콜백. 고르지 않았거나(취소) 읽지 못했으면 data = nullptr, size = 0, nameu8 = "" 입니다. nameu8 은 경로가 아닌
    /// 표시 이름(확장자 포함 — android 는 문서 제공자가 주는 이름)입니다. data·nameu8 은 콜백 동안만 유효합니다.
    using OpenFileCallback = Function<void(const uint8_t* data, size_t size, const char* nameu8)>;
    /// 파일 저장 콜백. 다 썼으면 true, 취소했거나 쓰지 못했으면 false.
    using SaveFileCallback = Function<void(bool saved)>;

    /// 연속된 원소를 range-for 로 읽기 위한 얇은 범위.
    template<class T>
    struct ConstRange {
        const T* first;
        const T* last;
        const T* begin() const { return first; }
        const T* end() const { return last; }
        size_t size() const { return static_cast<size_t>(last - first); }
        bool empty() const { return first == last; }
    };

    struct WindowCreationOptions{
        int width = 640, height = 360;
        bool resizable = true;
        bool decorated = true;
        /// true 면 창을 화면에 보이지 않게 만듭니다(포커스도 가져가지 않음). 데스크톱(windows·linux)만 뜻이 있고,
        /// android·web 은 이 칸을 무시하고 늘 보입니다. 숨긴 창도 이벤트·tick·프레임버퍼 크기는 보이는 창과 같습니다.
        bool hidden = false;
        /// true 면 한글 두벌식 손조합을 씁니다(PC 만 — android·web 은 무시하고 OS IME). Windows 는 창의 IME 문맥을 떼어
        /// OS IME 를 끄고, 날 키를 엔진이 조합해 composingText·확정 문자로 냅니다. 한/영 바꿈은 한/영 키와 오른쪽 Alt,
        /// 처음은 영문입니다(isHangulMode). false(기본)면 PC 는 OS IME 가 확정한 문자만 받습니다.
        bool handComposition = false;
        /// true 면 창을 보이기 전에 (x, y) 에 놓습니다(창 내용 영역의 왼쪽 위, 화면 픽셀 — setPosition 과 같은 단위).
        /// false(기본)면 자리는 OS 가 정합니다. PC 만 뜻이 있고 android·web·Wayland 는 무시합니다.
        bool positioned = false;
        int x = 0, y = 0;
        char titleu8[128] = u8"YERM";
    };

    /// 모니터 하나(Window::monitors). 값은 질의한 순간의 것이고, 모니터가 붙거나 떨어지면 목록이 바뀝니다.
    /// 좌표는 창 좌표 정책 그대로 화면 픽셀(per-monitor DPI 인식 실제 픽셀)이며 setPosition 과 같은 공간입니다.
    struct MonitorInfo {
        /// 모니터 전체 사각형(지금 해상도).
        int x = 0, y = 0, width = 0, height = 0;
        /// 작업 영역(작업 표시줄·도킹된 바를 뺀 것).
        int workX = 0, workY = 0, workWidth = 0, workHeight = 0;
        /// OS 배율(1 = 96 DPI). 좌표계와 무관한 정보이고 쓸지는 응용이 정합니다.
        vec2 contentScale = vec2(1.0f, 1.0f);
        bool primary = false;
        char nameu8[128] = {};
    };

    struct GUIConfig{
        // 지금은 설정할 것이 없습니다. windows 의 전용 이벤트 스레드는 설정이 아니라 항상 켜집니다(yr_gui_pc.cpp).
    };

    class pWindow;
    class InputRecording;

    namespace detail {
        /// 라이브러리 내부가 Window 의 비공개 상태에 닿는 통로. 정의는 내부 헤더에 있어
        /// 응용단에서는 불완전 타입입니다.
        struct WindowInternal;
    }

    class Window{
        friend class pWindow;
        friend struct detail::WindowInternal;
        public:
            static void configure(const GUIConfig& options = {});
            static pWindow create(const WindowCreationOptions& options = {});
            static Window& getMainWindow();
            void destroy();
            bool isValid() const;
        public:
            /// 모든 창의 이벤트를 처리하고 입력 프레임을 하나 넘깁니다. 아래 질의의 '이번 프레임'은
            /// 마지막 pollEvents 가 처리한 이벤트를 말합니다.
            bool pollEvents();
            void close();
            /// 창이 화면에서 사라졌는지. PC 는 최소화, 웹은 탭이 숨겨짐(document.hidden),
            /// android 는 앱이 화면에서 완전히 사라졌거나(STOP ~ START) 표면이 없을 때.
            /// 마지막 pollEvents 까지 반영된 값입니다.
            bool isHidden() const;
            /// 창이 입력 초점을 가졌는지. 키 입력은 초점이 있는 창으로만 옵니다.
            bool isFocused() const;
        public:
            // ---- 창 꼴(spec-18 Y). PC(windows·linux X11)만 뜻이 있습니다 ----
            // android·web 은 거절합니다: bool 함수는 false, getPosition 은 false(0,0), isDecorated·isMaximized·isFullscreenWindow 는 false,
            // monitors 는 빈 목록, monitorIndex 는 -1. getSize 는 모든 플랫폼에서 됩니다.
            // Wayland 는 응용이 창 자리를 정할 수 없어 위치가 드는 것(getPosition·setPosition·setRect·전체 화면 창)이 false 입니다.
            //
            // 위치·크기는 창 내용 영역(테두리 뺀 것)의 화면 픽셀입니다. set 은 이벤트 스레드에서 바로 적용되지만 get 은 이벤트로 갱신되는
            // 사본이라 **다음 pollEvents 뒤에** 새 값이 보입니다. 사본은 이벤트 차례대로 바뀌므로 같은 프레임의 getPosition() + cursorPos() 가
            // 화면 커서입니다(응용이 창을 끌어 옮길 때). 끄는 동안 커서가 창 밖으로 나가도 버튼을 누르고 있으면 이동·떼기가 옵니다
            // (Windows 는 GLFW 가 버튼을 누른 동안 마우스를 포획, X11 은 암묵 포획).
            //
            // 최대화 중이거나 전체 화면 창이면 setPosition·setSize·setRect·setDecorated 는 false 이고(restore·exitFullscreenWindow 먼저),
            // 전체 화면 창이면 maximize 도 false 입니다(minimize 는 됨).
            // minimize·maximize 는 숨긴 창(hidden)을 보이게 합니다(OS).
            /// 창 내용 영역의 왼쪽 위(화면 픽셀). 알 수 없으면 false 이고 (0, 0).
            bool getPosition(int* x, int* y) const;
            bool setPosition(int x, int y);
            /// 창(프레임버퍼) 크기. 창 좌표 정책상 창 크기와 같은 단위입니다. 최소화면 0 일 수 있습니다.
            void getSize(int* width, int* height) const;
            /// 안전 영역: 상태바·내비게이션 바·디스플레이 컷아웃에 가리지 않는 창 안쪽 사각형(창 좌표, getSize 와 같은 px, spec-35).
            /// android 는 GameActivity 창 insets(systemBars 와 displayCutout 의 변마다 큰 값)를 창 크기에서 뺀 것이고, PC·웹은 창 전체
            /// (0, 0, getSize)입니다. getSize 처럼 pollEvents 에서 갱신되는 사본이고 바뀜 콜백은 없습니다(회전·바 숨김 뒤 다시 질의).
            /// 표면이 없거나 크기가 0 이면 모두 0. UI 루트에 넣을지는 응용이 고릅니다(엔진은 스스로 쓰지 않음).
            void getSafeArea(int* x, int* y, int* width, int* height) const;
            bool setSize(int width, int height);
            /// 위치와 크기를 이벤트 스레드 한 번에 놓습니다(가장자리를 끌어 크기를 바꿀 때 — 따로 부르면 그 사이가 보일 수 있음).
            bool setRect(int x, int y, int width, int height);
            /// 테두리(OS 제목 표시줄·가장자리) 켜고 끄기. 내용 영역의 크기는 그대로 둡니다.
            bool setDecorated(bool decorated);
            bool isDecorated() const;
            bool minimize();
            bool maximize();
            /// 최소화·최대화에서 되돌립니다. 전체 화면 창이면 최소화에서 되돌릴 때만 됩니다.
            bool restore();
            bool isMaximized() const;
            /// 연결된 모니터 목록. 창이 하나도 없으면 빈 목록입니다(windows 는 이벤트 스레드를 한 번 오감).
            static Array<MonitorInfo> monitors();
            /// 창 사각형과 가장 많이 겹치는 모니터의 monitors() 번호. 겹치는 것이 없거나 알 수 없으면 -1.
            int monitorIndex() const;
            /// 사각형 (x, y, width, height) 과 가장 많이 겹치는 모니터 번호(같으면 앞 번호, 없으면 -1). monitorIndex 가 쓰는 셈입니다.
            static int pickMonitor(const MonitorInfo* list, size_t count, int x, int y, int width, int height);
            /// 테두리 없이 monitor 의 전체 사각형을 채웁니다(전체 화면 창). 어느 모니터인지는 응용이 고릅니다. 처음 들어갈 때
            /// 지금의 위치·크기·테두리·최대화 상태를 기억하고(최대화·최소화면 먼저 되돌려 보통 사각형을 기억), 들어가 있는 동안 다시 부르면
            /// 그 모니터로 옮기되 기억은 처음 것을 둡니다. 독점 전체 화면은 엔진이 지원하지 않습니다.
            bool enterFullscreenWindow(const MonitorInfo& monitor);
            /// 기억한 위치·크기·테두리·최대화로 돌아갑니다. 전체 화면 창이 아니면 false.
            bool exitFullscreenWindow();
            bool isFullscreenWindow() const;
        public:
            // ---- 커서 모양. 엔진은 스스로 바꾸지 않습니다(UI 는 원하는 모양을 알려 주기만 — ui::Root::wantedCursor, 놓는 것은 응용) ----
            /// 이 창 위에 있을 때의 커서 모양. 같은 값이면 아무 일도 하지 않습니다. windows 는 시스템 커서(GLFW 3.3 에 없는 대각·MOVE·
            /// NOT_ALLOWED 는 Windows 시스템 커서 그림을 GLFW 커서로 옮김), linux 는 GLFW 3.3 표준 커서(없는 넷은 ARROW·CROSSHAIR 로 대신),
            /// web 은 캔버스의 CSS cursor, android 는 아무 일도 하지 않습니다(값만 기억).
            void setCursor(CursorShape shape);
            CursorShape cursor() const;
        public:
            // ---- 입력 질의. 이 창에 들어온 입력만 봅니다. 주 창은 getMainWindow() 로 ----
            /// 주어진 키가 지금 눌려 있는지.
            bool isKeyDown(Key key) const;
            /// 주어진 키가 이번 프레임에 눌렸는지(같은 프레임에 눌렸다 떼여도 true).
            bool isKeyDownNow(Key key) const;
            /// 주어진 키가 이번 프레임에 떼였는지(같은 프레임에 떼였다 눌려도 true).
            bool isKeyUpNow(Key key) const;
            bool isKeyDown(MouseButton button) const;
            bool isKeyDownNow(MouseButton button) const;
            bool isKeyUpNow(MouseButton button) const;
            /// 마지막 커서 위치. 창 왼쪽 위가 0,0, 단위는 픽셀.
            vec2 cursorPos() const;
            /// 이번 프레임 스크롤의 합. 단위는 휠 눈금, y 는 위(멀어지는 쪽)가 +, x 는 오른쪽이 +.
            vec2 scroll() const;
            /// 이번 프레임에 들어온 키 입력을 들어온 순서대로.
            ConstRange<KeyInput> frameKeyInputs() const;
            /// 터치 칸 전부(MAX_TOUCHES 개). 쓰는 칸은 isPressed() 나 isUpNow() 로 거릅니다.
            ConstRange<Touch> touches() const;
            /// 이번 프레임에 들어온 확정 문자를 들어온 순서대로(TextCallback 과 같은 거름).
            /// 문자는 늘 받습니다(켜고 끄는 함수가 없음). 문자를 쓸지는 응용단(UI 의 입력칸 등)이 정합니다.
            ConstRange<char32_t> frameTextInputs() const;
            /// 지금 조합 중인 글(코드 포인트, 확정 전). 없으면 빈 범위. 프레임마다 질의합니다(바뀜 콜백 없음). android·web 은
            /// OS IME 의 조합 구역, PC 손조합 창은 엔진이 조합 중인 음절입니다. 확정되면 frameTextInputs 로 오고 여기서 빠집니다.
            /// 범위는 다음 pollEvents·cancelComposition 까지 유효합니다.
            ConstRange<char32_t> composingText() const;
            /// 조합 중인 글 안의 커서(코드 포인트 번호, 0~composingText().size()).
            uint32_t composingCursor() const;
            /// 지금 조합을 보내지 않고 버립니다(입력칸이 보이던 조합 글을 스스로 확정으로 넣은 뒤 — 포커스 잃음 등).
            /// 그 뒤 OS IME 가 늦게 보내는 같은 글의 확정은 오지 않습니다.
            void cancelComposition();
            /// 캐럿 사각형(창 왼쪽 위 기준 픽셀)을 알립니다. web 은 숨긴 입력칸을 그 자리로 옮겨 브라우저의 조합·후보 창이 거기
            /// 뜨게 합니다. android·PC 는 할 일이 없습니다(PC 손조합은 후보 창이 없음, Windows IMM32 자리 잡기는 하지 않음).
            void setTextCaret(vec2 pos, vec2 size);
            /// 글을 받는 입력칸의 확정 글(코드 포인트 count 개)과 선택(코드 포인트 번호, 순서 무관 — 같으면 캐럿)을 알립니다. 매 프레임
            /// 불러도 됩니다. android 는 조합 중이 아니고 IME 버퍼가 이것과 다르면 버퍼를 이 글·선택으로 채웁니다(빈 버퍼의 지우기는
            /// 키로 오지 않으므로 — 입력칸에 이미 있던 글을 소프트 키보드로 지우려면 버퍼에 있어야 함). PC·web 은 할 일이 없습니다.
            void setTextContext(const char32_t* chars, size_t count, uint32_t selectionStart, uint32_t selectionEnd);
            /// 손조합 창이 지금 한글 입력인지. 손조합이 아닌 창은 늘 false.
            bool isHangulMode() const;
            /// 창에 끌어다 놓인 파일 경로(UTF-8)를 들어온 순서대로 out 뒤에 붙이고 비웁니다(지난번 꺼낸 뒤 쌓인 것 — 프레임과 무관).
            /// 놓은 자리는 그때의 cursorPos 입니다(PC·web 은 놓기 직전에 커서가 그 자리로 옮겨짐). 파일 놓기는 PC(GLFW)·web 만 오고,
            /// android 는 늘 비어 있습니다. web 은 캔버스에 떨군 파일을 메모리 파일 시스템(/yr_drop/<번호>/<원래 이름>)에 써서 그 경로를 줍니다 —
            /// fopen 으로 읽고, 다음에 떨군 것이 들어올 때 지워집니다.
            void takeDroppedFiles(Array<String>* out);
        public:
            // ---- 클립보드·소프트 키보드 ----
            /// 클립보드에 UTF-8 글을 씁니다. web 은 브라우저에 맡기고 결과를 알 수 없습니다(사용자 조작 직후가 아니면
            /// 브라우저가 거절할 수 있음).
            void setClipboardText(const char* textu8);
            /// 클립보드 글을 읽어 callback 에 줍니다. **바로 부르지 않고** 뒤의 pollEvents 안에서 부릅니다(web 은 읽기가
            /// 비동기라 몇 프레임 뒤일 수 있음, 브라우저가 권한을 물을 수 있음). 그 전에 창이 파괴되면 부르지 않습니다.
            void requestClipboardText(ClipboardCallback callback);
            /// 소프트 키보드를 띄웁니다. android 는 시스템 키보드, web 은 숨긴 입력칸에 포커스를 주어 모바일 브라우저의
            /// 키보드가 뜨게 합니다(브라우저가 사용자 조작 없이는 거절할 수 있음). windows·linux 는 아무 일도 하지 않습니다.
            void showSoftKeyboard();
            /// 소프트 키보드를 내립니다. windows·linux 는 아무 일도 하지 않습니다.
            void hideSoftKeyboard();
            /// 창 아래에서 소프트 키보드가 덮는 높이(px, 창 좌표 — 앱 요청 E6). 내려가 있으면 0. android 는 GameActivity 창 insets 의
            /// IME 종류 아래 변이라 키보드 밑의 내비 바까지 듭니다(getSafeArea 의 아래 여백과 겹침 — 둘 중 큰 쪽을 비키면 됨).
            /// getSafeArea 처럼 pollEvents 에서 갱신되는 사본이고(키보드가 오르내리면 그 tick 이 깸) 바뀜 콜백은 없습니다.
            /// 창 높이로 자르고, 표면이 없으면 0. windows·linux·web 은 늘 0(모바일 브라우저 키보드는 아직 모름).
            int getSoftKeyboardHeight() const;
        public:
            // ---- 시스템 파일 고르기 ----
            // 콜백은 **바로 부르지 않고** 뒤의 pollEvents 안에서 부릅니다. 요청이 겹치면 들어온 차례로 하나씩 고릅니다.
            // windows 는 대화상자가 닫힐 때까지 그 pollEvents 가 멈춥니다(대화상자는 이벤트 스레드에서 뜸). android 는 시스템 문서 고르기
            // (ACTION_OPEN_DOCUMENT·ACTION_CREATE_DOCUMENT)가 앞에 뜨고 여러 프레임 뒤에 옵니다(그동안 앱은 멈춤·표면 잃음을 겪을 수 있음).
            // web 은 열기가 <input type=file>(브라우저는 누르기 같은 사용자 조작 뒤에만 띄움 — 그 프레임이나 다음 프레임에 요청), 저장은
            // 내려받기를 시작하고 true(어디에 썼는지·취소는 알 수 없음). linux 는 지원하지 않아 다음 pollEvents 에서 취소(열기 nullptr,
            // 저장 false)로 옵니다. 그 전에 창이 파괴되면 부르지 않습니다.
            /// 파일 하나를 골라 그 내용을 callback 에 줍니다. extensions 는 ';' 로 가른 확장자(점 없이, 예 "png;jpg") — 빈 글이나
            /// nullptr 이면 모든 파일. android 는 확장자를 MIME 꼴로 바꿔 거릅니다(모르는 확장자는 빠짐).
            void requestOpenFile(const char* extensions, OpenFileCallback callback);
            /// 저장할 자리를 골라 data(size 바이트 — 부를 때 복사해 둠)를 씁니다(있으면 덮어씀). suggestedNameu8 은 처음 보이는 파일 이름
            /// (확장자 포함 — windows 는 그 확장자로 거르고 붙여 줌), mime 은 android 의 문서 꼴(예 "image/svg+xml", nullptr 이면
            /// "application/octet-stream").
            void requestSaveFile(const char* suggestedNameu8, const char* mime, const uint8_t* data, size_t size, SaveFileCallback callback);
        public:
            // ---- 콜백 등록. 돌려받은 티켓이 사라지거나 reset 되면 해지됩니다 ----
            // 콜백은 pollEvents 안에서 이벤트를 처리하는 순서대로 불리고, 그 시점의 질의 상태는 이미 갱신돼 있습니다.
            // 티켓은 **창보다 먼저** 놓아야 합니다(창이 파괴되면 티켓이 가리키는 목록도 사라짐).
            // 콜백 안에서 자기 티켓을 놓으면 그 순간 콜백 객체가 파괴되므로, 그 뒤에는 캡처를 건드리지 마십시오.
            /// key 가 눌리거나 떼일 때. 키마다 따로 등록합니다.
            UniqueTicket addKeyCallback(Key key, KeyCallback callback);
            /// 창 크기가 바뀔 때. 연속으로 바뀌면 최신 값만 올 수 있습니다.
            UniqueTicket addResizeCallback(ResizeCallback callback);
            /// 확정 문자가 들어올 때.
            UniqueTicket addTextCallback(TextCallback callback);
        public:
            // ---- 합성 입력(spec-42 IG-0). 플랫폼·포커스·숨김과 무관하게 이 창에 들어갑니다. 빌드 옵션 없이 늘 있습니다 ----
            // 넣은 것은 창마다 줄에 쌓이고, 다음 pollEvents 가 OS 이벤트를 처리한 **뒤에** 넣은 순서대로 같은 길(질의·KeyInput·콜백)로
            // 들어갑니다. injectFrameBreak 를 만나면 거기서 멈추고 나머지는 그다음 pollEvents 로 넘깁니다(여러 프레임 각본).
            // PC 손조합은 거치지 않습니다 — 한글은 injectComposition(조합 중 글)·TEXT(확정 문자)로 직접 넣습니다.
            // 합성 입력의 콜백 안에서 이 창을 파괴하면 안 됩니다(남은 줄을 이어 처리하므로).
            /// 사건 하나를 줄에 넣습니다. 모르는 kind·범위 밖 touchId 는 넣지 않습니다(YR_DEBUG_ALERT).
            void injectInput(const InputEvent& event);
            /// 조합 중 글(composingText·composingCursor)을 바꾸는 것을 줄에 넣습니다. size 가 0 이면 조합 없음. cursor 는 0~size 로 자릅니다.
            void injectComposition(const char32_t* text, size_t size, uint32_t cursor);
            /// 다음 클립보드 읽기(requestClipboardText)에 OS 클립보드 대신 이 글로 답합니다(한 번 — 줄 순서와 무관하게, 요청이 있는
            /// 첫 pollEvents 에서). 다시 부르면 앞의 것을 바꿉니다.
            void injectClipboard(const char* textu8, size_t length);
            /// 줄의 이 자리에서 프레임을 나눕니다(앞은 이번 pollEvents, 뒤는 그다음 pollEvents).
            void injectFrameBreak();
            /// true 면 실제 입력(키·문자·조합·마우스·휠·터치, 초점을 잃을 때의 일괄 떼기)을 버립니다. 창 사건(닫기·크기·최소화·초점 값)은 그대로.
            /// 꺼짐 → 켜짐이면 다음 pollEvents 에서 눌린 키·버튼·터치를 모두 떼고 조합 글을 비운 뒤 합성 입력을 넣습니다(콜백은 그 안에서).
            void blockRealInput(bool block);
            bool isRealInputBlocked() const;
        public:
            // ---- 입력 녹화(spec-42 IG-1, yr_input_record.h). 재생은 InputReplay(scene/yr_input_replay.h) ----
            // 프레임 루프의 같은 자리(pollEvents 앞)에서 녹화를 시작하고 재생을 play 하십시오. 녹화 프레임은 endInputFrame 사이의 pollEvents 입니다.
            /// out 에 이어 씁니다(창 크기를 머리에 적음, 시드는 응용이 넣음). 이미 녹화 중이면 out 으로 바꿉니다. out 은 녹화가 끝날 때까지 살아 있어야 합니다.
            void startInputRecording(InputRecording* out);
            void stopInputRecording();
            bool isInputRecording() const;
            /// 프레임마다 한 번(이번 pollEvents 뒤, 다음 pollEvents 앞): 이 프레임의 dt 를 남기고 녹화 프레임을 넘깁니다. 녹화 중이 아니면 아무것도.
            void endInputFrame(uint64_t dtNs);
            /// 녹화의 앞 recordCount 개 레코드를 빈 입력 상태에 콜백 없이 적용해 이 창의 입력 상태(눌림·커서·터치·조합)를 덮어씁니다.
            /// 덮어쓴 눌림은 '이번 프레임' 질의(isKeyDownNow 등)·frameKeyInputs·frameTextInputs 에는 보이지 않습니다. 넣지 않은 합성 입력 줄과
            /// 주입 클립보드는 버립니다. 클립보드 레코드는 적용하지 않습니다. recordCount 가 레코드 수보다 크면 전부.
            void restoreInputState(const InputRecording& recording, uint32_t recordCount);
#if defined(YR_USE_GL3) || defined(YR_USE_GLES3) || defined(YR_USE_WEBGL)
        public:
            // GL 계열 전용. 다른 백엔드 빌드에는 선언 자체가 없습니다(설계 03 §3.2).
            /// 이 창의 GL 컨텍스트를 호출 스레드의 현재 컨텍스트로 둡니다.
            void setMainThread();
#endif
#if defined(YR_USE_GL3) || defined(YR_USE_GLES3)
            // WebGL 은 스왑 간격을 바꿀 수 없고 present 가 암묵(rAF 끝)이라 아래 둘이 없습니다.
            /// 현재 컨텍스트의 스왑 간격을 설정합니다. 1 = vsync, 0 = 끔. setMainThread 뒤에 부릅니다.
            void glRefreshInterval(int count);
            /// 0번 프레임버퍼의 내용을 화면에 보여줍니다. **false 면 컨텍스트를 잃은 것**입니다(GLES3 의
            /// EGL_CONTEXT_LOST. 한 번 잃으면 계속 false). GL3 는 실패를 알 수 없어 항상 true.
            bool glPresent();
#endif
        private:
            void operator=(const Window&) = delete;
            Window(const Window&) = delete;
            ~Window();
            Window() = default;
            void* p{};
    };

#if defined(YR_PLATFORM_WINDOWS)
    /// YR_DEBUG_ALERT 의 Windows 오류창(setDebugAlertDialog 에 거는 것 — 앱 들머리가 시험이 아닐 때 겁니다). 파일:줄·함수·알림 글과
    /// "중단"/"계속" 단추, "다시 보지 않기" 체크(이 실행에서 같은 파일:줄은 다시 띄우지 않음 — 로그는 계속). 여러 스레드의 창은 차례로 하나씩.
    /// "중단"이면 true(호출 자리에서 트랩).
    bool showDebugAlertDialog(const char* file, int line, const char* func, const char* text);
#endif

#if defined(YR_PLATFORM_ANDROID)
    /// 앱용 android 다리(JNI — 앱 요청 E1). 진입점이 받은 GameActivity 의 것이라 창이 생기기 전에도 씁니다(진입점 전이면 nullptr).
    /// 권한·다른 앱으로 열기·저장소 목록처럼 엔진이 감싸지 않은 Java API 를 앱이 직접 부를 때 씁니다.
    namespace android {
        /// 프로세스의 JavaVM(<jni.h> 의 JavaVM*).
        _JavaVM* javaVM();
        /// GameActivity 의 Java 객체(<jni.h> 의 jobject, 전역 참조 — 액티비티가 쥐므로 놓지 않음). 클래스 로더·Context 로 씁니다.
        _jobject* activity();

        /// 이 스레드의 JNIEnv 를 쥡니다. 붙어 있지 않았으면 붙이고 끝에 뗍니다. 지역 참조는 틀(PushLocalFrame(32)) 안에서 만들어
        /// 나갈 때 한꺼번에 놓습니다(android_main·작업 스레드는 Java 로 돌아가지 않아 지역 참조가 저절로 풀리지 않음). 끝에 남은
        /// 예외는 지웁니다. env 가 nullptr 이면 붙지 못한 것(진입점 전 포함). 엔진 안의 JNI 도 이것을 씁니다.
        class JniScope {
        public:
            JniScope();
            ~JniScope();
            /// 예외가 났으면 지우고 true.
            bool failed();
            _JNIEnv* env{};
        private:
            bool attached = false;
            bool framed = false;
            JniScope(const JniScope&) = delete;
            JniScope& operator=(const JniScope&) = delete;
        };
    }
#endif

    class pWindow{
        friend class Window;
        public:
            inline Window* operator->(){ return &handle; }
        private:
            explicit pWindow(void* v);
            Window handle;
    };
}

#endif
