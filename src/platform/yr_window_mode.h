#ifndef YR_WINDOW_MODE_H_
#define YR_WINDOW_MODE_H_

// 창 꼴(spec-18 Y)의 플랫폼 공통 부분. 창 시스템을 부르지 않는 셈만 둡니다(CPU 단위 시험이 이 파일과 yr_window_mode.cpp 만으로 돎).
//   Window::pickMonitor        가장 많이 겹치는 모니터(yr_gui.h 선언, yr_window_mode.cpp 정의)
//   detail::FullscreenRestore  전체 화면 창에 들어가기 전 상태 기억(플랫폼 구현이 창 상태 안에 둠)

namespace yr::detail {

    /// 전체 화면 창에 들어가기 전의 위치·크기·테두리·최대화를 기억합니다. 들어가 있는 동안 다시 들어가도 처음 것을 둡니다.
    class FullscreenRestore {
    public:
        struct Placement {
            int x = 0, y = 0, width = 0, height = 0;   // 보통(최대화 아닌) 사각형
            bool decorated = true;
            bool maximized = false;
        };
        /// 들어갈 때 지금 상태를 줍니다. 처음 들어가는 것이면 기억하고 true, 이미 들어가 있으면 기억을 그대로 두고 false.
        bool enter(const Placement& current);
        /// 나올 때. 들어가 있었으면 기억한 것을 restore 에 쓰고 상태를 끕니다. 아니면 false(restore 는 그대로).
        bool exit(Placement* restore);
        bool active() const { return on; }
    private:
        Placement saved{};
        bool on = false;
    };
}

#endif // YR_WINDOW_MODE_H_
