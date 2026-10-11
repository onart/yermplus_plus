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

    /// 창별 그래픽스 설정. 창과 수명이 같도록 플랫폼의 창 상태 안에 둡니다
    /// (Window 에는 멤버를 더할 수 없음). 플랫폼 구현은 들고만 있고 읽지 않습니다.
    struct WindowGfx {
        bool vsync = true;   // setVSync 가 기록, present 노드가 읽어 반영. 실제 적용 상태는 백엔드가 따로 듦
    };

    /// 창의 그래픽스 설정 칸. 유효하지 않은 창이면 nullptr.
    WindowGfx* windowGfx(const Window& w);
}

#endif // YR_GUI_INTERNAL_H_
