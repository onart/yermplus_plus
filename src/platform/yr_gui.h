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
        bool threadedPoll = false; // windows에서 true 필요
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
