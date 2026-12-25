#ifndef YR_GUI_INTERNAL_H_
#define YR_GUI_INTERNAL_H_

// GUI 의 내부 헤더. 그래픽스 백엔드처럼 창의 네이티브 상태가 필요한 엔진 소스만 include 합니다.
//
// 응용단은 yr_gui.h 만 봅니다. 여기 있는 것을 공개 헤더에 두면 반환 타입 때문에
// <Windows.h>, <android/native_window.h> 같은 플랫폼 헤더가 응용단까지 새어 나갑니다.
// 그래서 네이티브 핸들은 전부 void* / 정수로 들고, 타입 복원은 받는 쪽(백엔드)이 합니다.
//
// YR_INTERNAL 은 CMake 가 엔진 소스에만 붙입니다(src/CMakeLists.txt, cmake/YrBackend.cmake).
#ifndef YR_INTERNAL
#   error "yr_gui_internal.h 는 엔진 내부 헤더입니다. 응용단에서는 yr_gui.h 만 include 하십시오."
#endif

#include "yr_gui.h"

#include <cstdint>
#include "../core/yr_unique_ptr.h"
#include "../core/yr_string.h"
#include "../core/yr_array.h"
#include "../core/yr_time.h"

namespace yr::detail {

    struct WindowInternal {
        /// 플랫폼 구현의 창 상태. 무엇이 들어 있는지는 플랫폼 구현만 압니다.
        static void* value(const Window& w) noexcept { return w.p; }
    };

    /// 표면 생성에 필요한 네이티브 핸들. 플랫폼마다 필드가 다릅니다.
    ///
    /// PC 의 창 관리는 전부 GLFW 입니다. 여기서 꺼내는 것은 그래픽스 표면을 만드는 데 넘길
    /// 값뿐이고, GLFW 를 우회하는 경로가 아닙니다. Vulkan 은 glfwCreateWindowSurface 로 GLFW 가
    /// 표면까지 만들어 주므로 X11/Wayland 나 HINSTANCE 를 알 필요가 없습니다.
    struct NativeHandle {
#if defined(YR_PLATFORM_WINDOWS) || defined(YR_PLATFORM_LINUX)
        void* glfwWindow;   // GLFWwindow*. Vulkan 은 glfwCreateWindowSurface, GL 은 컨텍스트
#   if defined(YR_PLATFORM_WINDOWS)
        void* hwnd;         // HWND. D3D11/12 스왑체인 전용
#   endif
#elif defined(YR_PLATFORM_ANDROID)
        void* window;       // ANativeWindow*. 표면이 없는 동안(TERM_WINDOW ~ INIT_WINDOW) nullptr
#elif defined(YR_PLATFORM_WEB)
        const char* canvas; // 캔버스 CSS 선택자
#else
#   error "알 수 없는 플랫폼입니다."
#endif
        /// 프레임버퍼 크기(창 좌표 정책상 창 크기와 같은 단위). 최소화 등이면 0.
        /// PC 는 이벤트로 갱신되는 메인 스레드 사본, android 는 그 순간의 ANativeWindow 값, 웹은 캔버스 크기.
        /// 그래픽스는 플랫폼 함수(glfwGetFramebufferSize 등)를 직접 부르지 말고 이 값을 씁니다
        /// (windows 는 GLFW 가 다른 스레드에 있어 부를 수 없음).
        int width;
        int height;
        /// 표면이 붙을 때마다 1 씩 오르는 번호. 0 이면 표면이 붙은 적이 없거나 창이 무효.
        /// gfx 는 자기가 표면을 만든 세대와 비교해 **다르면 다시 만듭니다.** 핸들 비교로는
        /// 부족합니다 - android 는 TERM_WINDOW 와 INIT_WINDOW 가 한 번의 poll 안에 연달아 올 수
        /// 있고, 새 ANativeWindow 가 옛 주소와 같을 수도 있습니다.
        /// PC·web 은 창이 사는 동안 표면이 바뀌지 않으므로 1 로 고정입니다.
        uint32_t surfaceGeneration;
    };

    /// 창의 현재 네이티브 핸들. 유효하지 않은 창이면 전부 0.
    /// android 는 **표면이 바뀌면 값도 바뀌므로** 표면을 만들 때마다 새로 물어야 합니다.
    NativeHandle nativeHandle(const Window& w);

#if defined(YR_USE_GLES3)
    /// android GLES: 잃은 EGL 컨텍스트를 버리고 같은 설정으로 새로 만들어 이 스레드에 붙입니다(spec-62). 표면이 있으면 그것도 새로 만들고
    /// 표면 세대를 올립니다. 실패하면 false 이고 다시 부를 수 있습니다. tick 스레드에서.
    bool recreateGLContext();
#endif

    /// 창별 그래픽스 설정. 창과 수명이 같도록 플랫폼의 창 상태 안에 둡니다
    /// (Window 에는 멤버를 더할 수 없음). 플랫폼 구현은 들고만 있고 읽지 않습니다.
    struct WindowGfx {
        bool vsync = true;   // setVSync 가 기록, present 노드가 읽어 반영. 실제 적용 상태는 백엔드가 따로 듦
    };

    /// 창의 그래픽스 설정 칸. 유효하지 않은 창이면 nullptr.
    WindowGfx* windowGfx(const Window& w);

    // ---- 대기 루프(spec-49 EL) — 플랫폼마다 yr_gui_*.cpp -------------------------------------------------
    /// 창 사건·signalWindowEvents·쌓인 원인(detail::wakeNextTick)이 올 때까지, timed 면 until 까지 잡니다. tick 스레드(pollEvents 앞).
    /// 돌아온 뒤의 pollEvents 가 사건을 처리합니다. 대기 꼴 앱(YR_WAIT_LOOP)만 부릅니다.
    void waitWindowEvents(TimePoint until, bool timed);
    /// 잠든 waitWindowEvents 를 깨웁니다. 아무 스레드에서나(Context::wake).
    void signalWindowEvents();
#if defined(YR_PLATFORM_WEB)
    /// 웹의 잠(spec-49 EL). 막아 기다릴 수 없어 메인 루프를 멈추고 timed 면 until 에 다시 켜는 타이머를 겁니다. 잤으면 true —
    /// 부른 tick 은 그대로 끝내고, 다시 켜진 뒤의 tick 이 사건을 처리합니다. 예정 시각이 지났거나 창이 닫히는 중이면 false.
    /// 웹에서는 waitWindowEvents 대신 이것을 씁니다.
    bool pauseWindowEvents(TimePoint until, bool timed);
    /// JS 쪽 값(숨긴 입력칸 글·놓은 파일·클립보드·파일 고르기·캔버스 크기)이 와서 깨웠는지. 읽으면 내립니다.
    bool takeWebWake();
#endif

#if defined(YR_PLATFORM_ANDROID)
    /// 진입점이 넘긴 android_app*. 창보다 먼저 있으므로 창 없이도 씁니다(asset 읽기 등).
    void* androidApp();
    /// 화면에서 완전히 사라진 동안(APP_CMD_STOP ~ START) true. tick 스레드.
    bool androidStopped();
#endif

    // ---- 입력 상태 (yr_input.cpp) ----------------------------------------------------------------
    //
    // 창마다 하나. 플랫폼 구현이 창 상태 안에 두고, pollEvents 안에서 아래 input* 함수로 갱신합니다.
    // '이번 프레임'은 전역 프레임 번호 하나로 정합니다. pollEvents 가 처리 전에 beginInputFrame() 을
    // 부르므로, 그 뒤 처리된 이벤트가 이번 프레임 것입니다. 웹처럼 이벤트가 프레임 사이에 바로 오는
    // 플랫폼은 쌓아 두었다가 pollEvents 안에서 넣습니다.

    struct InputState {
        /// 눌림 상태. frame 은 눌린 프레임, 떼였으면 떼인 프레임의 부호 반전. count 는 같은 프레임 안에서
        /// 반대 방향으로 바뀐 횟수(눌렸다 떼인 것을 '이번 프레임에 눌림/떼임' 둘 다로 보이게).
        struct Press {
            int32_t frame = 0;
            uint32_t count = 0;
        };
        Press keys[static_cast<size_t>(Key::COUNT)];
        Press mouse[static_cast<size_t>(MouseButton::COUNT)];
        vec2 cursor;
        vec2 scroll;
        int32_t scrollFrame = 0;
        Array<KeyInput> frameKeys;
        int32_t frameKeysFrame = 0;
        Touch touches[Touch::MAX_TOUCHES];
        int64_t nativeTouchId[Touch::MAX_TOUCHES]{};   // 칸별 플랫폼 포인터 번호(쓰는 동안만 의미)

        // ---- 콜백 ----
        /// 키별 콜백 목록. 처음 등록할 때 만듭니다(대부분의 키는 등록이 없음).
        UniquePtr<TicketVector<KeyCallback, 4>> keyCallbacks[static_cast<size_t>(Key::COUNT)];
        TicketVector<ResizeCallback, 4> resizeCallbacks;
        int lastWidth = 0, lastHeight = 0;   // 크기 콜백에 마지막으로 알린 값
        bool sizeKnown = false;

        // ---- 문자·클립보드 ----
        Array<char32_t> frameText;
        int32_t frameTextFrame = 0;
        TicketVector<TextCallback, 4> textCallbacks;
        /// requestClipboardText 가 쌓은 것. 플랫폼 구현이 pollEvents 안에서 글을 얻어 deliverClipboard 로 넘깁니다.
        Array<ClipboardCallback> clipboardRequests;

        // ---- 조합(P6) ----
        /// 지금 조합 중인 글(프레임과 무관하게 이어짐 — 플랫폼이 inputComposition 으로 바꿈).
        Array<char32_t> composing;
        uint32_t composingCursor = 0;
        /// 손조합 창의 한/영 상태(PC 만 씀).
        bool hangulMode = false;

        // ---- 파일 놓기(PC) ----
        /// 끌어다 놓인 파일 경로(UTF-8). takeDroppedFiles 가 꺼냅니다.
        Array<String> droppedFiles;

        // ---- 합성 입력(spec-42 IG-0) ----
        /// 줄의 한 칸. EVENT 는 event, COMPOSITION 은 injectedChars 의 [textStart, textStart + textSize) 와 cursor.
        struct Injected {
            enum class Type : uint8_t { EVENT, COMPOSITION, FRAME_BREAK, RELEASE_ALL };
            Type type = Type::EVENT;
            InputEvent event;
            uint32_t textStart = 0, textSize = 0, cursor = 0;
        };
        /// 넣은 순서대로. injectedHead 앞은 이미 넣은 것(줄을 다 비우면 둘 다 비움).
        Array<Injected> injected;
        size_t injectedHead = 0;
        Array<char32_t> injectedChars;
        /// injectClipboard 의 글(hasInjectedClipboard 일 때만 뜻이 있음).
        String injectedClipboard;
        bool hasInjectedClipboard = false;
        /// blockRealInput. 켜져 있으면 input* 함수가 injecting 이 아닐 때 들어온 것을 버립니다.
        bool realInputBlocked = false;
        /// applyInjected 가 넣는 동안만 true(막혀 있어도 통과).
        bool injecting = false;
        /// 막기가 켜진 뒤 첫 applyInjected 에서 모두 떼고 조합을 비움.
        bool releasePending = false;

        // ---- 입력 녹화(spec-42 IG-1) ----
        /// startInputRecording 의 대상(없으면 녹화 안 함). 레코드의 frame 은 frameDts 의 길이.
        InputRecording* recording = nullptr;
        /// inputReleaseAll 안처럼 한 레코드로 묶은 동안 안쪽 input* 가 따로 남기지 않게(0 보다 크면 남기지 않음).
        uint32_t recordMute = 0;

        // ---- 시스템 파일 고르기 ----
        /// requestOpenFile·requestSaveFile 하나.
        struct FileRequest {
            bool save = false;
            /// 열기: ';' 로 가른 확장자, 저장: 제안 파일 이름(UTF-8).
            String text;
            /// 저장: android 문서 꼴.
            String mime;
            /// 저장: 쓸 바이트.
            Array<uint8_t> data;
            OpenFileCallback openCallback;
            SaveFileCallback saveCallback;
        };
        /// 들어온 차례. 맨 앞이 지금 고르는 것(플랫폼이 시작했으면) — 플랫폼 구현이 pollEvents 안에서 deliverOpenFile·deliverSaveFile 로 끝냅니다.
        Array<FileRequest> fileRequests;
    };

    enum class TouchAction : uint8_t { DOWN, MOVE, UP };

    /// 창의 입력 상태 칸(플랫폼 구현). 유효하지 않은 창이면 nullptr.
    InputState* inputState(const Window& w);

    /// 입력 프레임을 하나 넘깁니다. pollEvents 가 이벤트를 처리하기 전에 한 번 부릅니다.
    void beginInputFrame();
    void inputKey(InputState& s, Key key, bool down);
    /// 길게 눌러 생긴 반복 하나. frameKeys 에만 넣습니다(눌림 상태·키 콜백은 그대로).
    void inputKeyRepeat(InputState& s, Key key);
    /// 조합 중인 글을 바꿉니다(text 가 비면 조합 없음). cursor 는 0~size 로 자릅니다.
    void inputComposition(InputState& s, const char32_t* text, size_t size, uint32_t cursor);
    void inputMouseButton(InputState& s, MouseButton button, bool down);
    void inputCursor(InputState& s, vec2 pos);
    void inputScroll(InputState& s, vec2 delta);
    /// nativeId 는 플랫폼 포인터 번호. 같은 터치 동안 같아야 하고, 끝난 뒤에는 재사용돼도 됩니다.
    void inputTouch(InputState& s, int64_t nativeId, TouchAction action, vec2 pos);
    /// 눌린 키·버튼을 전부 떼고 진행 중인 터치를 끝냅니다(포커스를 잃었는데 플랫폼이 떼기를 안 보낼 때).
    void inputReleaseAll(InputState& s);
    /// 창(프레임버퍼) 크기를 알립니다. 지난번 알린 값과 다를 때만 크기 콜백을 부릅니다. 처음 한 번은
    /// 기록만 합니다. pollEvents 안에서 부릅니다(콜백이 tick 안에서만 돌도록).
    void notifyResize(InputState& s, int width, int height);
    /// 확정 문자 하나. 제어 문자·서로게이트·범위 밖은 버립니다(공개 헤더의 TextCallback 설명).
    void inputText(InputState& s, char32_t codepoint);
    /// 쌓인 클립보드 요청을 모두 이 글로 부르고 비웁니다. 콜백 안에서 다시 요청한 것은 다음 번으로 남습니다.
    void deliverClipboard(InputState& s, const char* textu8, size_t length);
    /// 조합 중 글을 비웁니다. 응용이 부른 cancelComposition·소프트 키보드용이라 실제 입력 막기와 무관합니다
    /// (inputComposition 은 실제 입력이라 막힘).
    void clearComposition(InputState& s);
    /// 합성 입력 줄을 넣습니다(spec-42 IG-0). pollEvents 가 OS 이벤트를 다 처리한 뒤, 클립보드 읽기 전에 창마다 한 번 부릅니다.
    /// 첫 프레임 나눔까지 넣고, 그동안 콜백이 넣은 것은 다음 번으로 남깁니다. 주입한 클립보드 글이 있고 요청이 있으면 여기서 답합니다.
    void applyInjected(InputState& s);

    /// 맨 앞 파일 요청(열기여야 함)을 빼고 그 콜백을 부릅니다(취소·실패는 nullptr, 0, ""). 콜백 안에서 다시 요청한 것은 뒤에 남습니다.
    void deliverOpenFile(InputState& s, const uint8_t* data, size_t size, const char* nameu8);
    /// 맨 앞 파일 요청(저장이어야 함)을 빼고 그 콜백을 부릅니다.
    void deliverSaveFile(InputState& s, bool saved);
}

#endif // YR_GUI_INTERNAL_H_
