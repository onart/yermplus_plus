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
// 세 구현 모두 이 헤더가 선언한 것을 전부 정의해야 합니다.

namespace yr {

    struct WindowCreationOptions{
        int width = 640, height = 360;
        bool resizable = true;
        bool decorated = true;
        char titleu8[128] = u8"YERM";
    };

    struct GUIConfig{
        // 지금은 설정할 것이 없습니다. windows 의 전용 이벤트 스레드는 설정이 아니라 항상 켜집니다(yr_gui_pc.cpp).
    };

    class pWindow;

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
            bool pollEvents();
            void close();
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
