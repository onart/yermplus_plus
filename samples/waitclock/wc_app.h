#ifndef WC_APP_H_
#define WC_APP_H_

// 대기 루프 견본 시계(spec-49 EL4)의 들머리 걸이. yr_app_main.cpp 가 YR_WAITCLOCK 일 때 부릅니다(실험장 LightLab 과 같은 꼴).
// 같은 소스를 대기 꼴(yerm_waitclock_<b>, yr_wait_loop_app)과 늘 도는 꼴(yerm_waitclock_busy_<b>)로 지어 놀 때의 비용을 견줍니다.
//   그림   7 획 숫자로 시:분:초. 1 초 주기 Updatee 가 시각을 다시 그리고, 마우스를 누르거나 화면을 누르면 색이 바뀝니다
//          (주기 깨움·입력 깨움을 둘 다 씀). 대기 꼴은 그 두 때만 tick·그리기를 하고 나머지는 잡니다.
//          고른 색은 앱 설정(Settings "waitclock", spec-55 ST3)에 남아 다음에 켜도 그대로입니다.
//   windowOptions  창을 만들기 전 argv 를 봄(--size·--hidden).
//   start          본체(ClockApp, wc_app.cpp)를 올림. 끝낼 때 스스로 지움.
//   exitCode       끝난 뒤의 종료 코드(0 성공, 1 준비 실패·인자 오류).
//
// 명령줄: [--size WxH] [--hidden] [--seconds N]
//   --seconds N  첫 1 초(준비)를 뺀 뒤 N 초를 재고 창을 닫아 요약 줄을 냅니다(전력 비교). 없으면 손으로 닫을 때까지(닫을 때도 요약 줄).
//   --hidden     창을 숨김(데스크톱만).
// 요약 줄: "[waitclock] mode=<wait|busy> backend=<b> seconds=<s> ticks=<n> ticks_per_s=<r> idle_ms=<잔 시간 합> cpu_ms=<프로세스 CPU>"
//   cpu_ms 는 웹에서 -1(알 수 없음).

namespace yr {
    struct WindowCreationOptions;
}

namespace yr::wc {

    class WaitClockApp {
    public:
        static WindowCreationOptions windowOptions(int argc, char** argv);
        static void start(int argc, char** argv);
        static int exitCode();
    };
}

#endif // WC_APP_H_
