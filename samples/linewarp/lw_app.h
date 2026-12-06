#ifndef LW_APP_H_
#define LW_APP_H_

// 선 비틀기 앱(SI-H4)의 들머리 걸이. yr_app_main.cpp 가 YR_LINEWARP 일 때 부릅니다(벡터 트레이스 앱과 같은 꼴).
//   windowOptions  창을 만들기 전 argv 를 봄.
//   start          본체(LwApp, lw_app.cpp)를 올림. 끝낼 때 스스로 지움.
//   exitCode       끝난 뒤의 종료 코드(0 성공, 1 준비 실패·인자 오류·--a/--b 를 못 읽음).
//
// 명령줄: [--size WxH] [--hidden] [--frames N] [--a 파일] [--b 파일] [--t F] [--sweep]
//   --a·--b 파일  시작할 때 그 그림을 원본 A·B 로 엶(없으면 만든 무늬 그림 — 시작부터 해 볼 수 있게 보기 획 한 짝도 둠).
//   --frames N    N 프레임 그린 뒤 창을 닫음(스모크). 없으면 손으로 닫을 때까지.
//   --t F         t 처음 값(0~1).
//   --hidden      창을 숨김(데스크톱만).
//   --sweep       프레임마다 t 를 0.01 씩 오감(끌기 흉내 — 재기). 끝(--frames)에 단계별 ms 로그.
//
// 손 조작: A·B 위에서 왼쪽 끌기 = 획 그리기(k 번째 A 획과 k 번째 B 획이 짝, 끝이 처음과 가까우면 닫힌 획),
//   오른쪽·가운데 끌기 = 옮기기, 휠 = 확대·축소, 오른쪽 두 번 누름 = 맞춤. PC 는 그림 파일을 A·B 자리에 끌어다 놓아도 엶.

namespace yr {
    struct WindowCreationOptions;
}

namespace yr::lw {

    class LineWarpApp {
    public:
        static WindowCreationOptions windowOptions(int argc, char** argv);
        static void start(int argc, char** argv);
        static int exitCode();
    };
}

#endif // LW_APP_H_
