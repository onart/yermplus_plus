#ifndef HB_APP_H_
#define HB_APP_H_

// 헤어 보드(spec-33 H1 — 헤어의 뭉침·합침을 돌려 보며 매개를 바꿔 보는 손 앱)의 들머리 걸이. yr_app_main.cpp 가 YR_HAIRBOARD 일 때 부릅니다.
//   windowOptions  창을 만들기 전 argv 를 봄.
//   start          본체(BoardApp, hb_app.cpp)를 올림. 끝낼 때 스스로 지움.
//   exitCode       끝난 뒤의 종료 코드(0 성공, 1 준비 실패·인자 오류).
//
// 손 조작: 왼쪽 끌기 = 돌리기, 오른쪽 끌기 = 옮기기, 휠 = 다가가기, F = 처음 보기, Tab = 판 숨김/보임.
//
// 명령줄: [--size WxH] [--hidden] [--frames N] [--view shaded|merge|clumps|roots] [--yaw 도] [--pitch 도] [--dist D] [--set 키=값]... [--shot 파일.png [--panel]]
//   --set   조절 판의 수 하나를 처음 값으로(키는 hb_app.cpp 의 KNOBS 표).
//   --shot  판 없이 헤어만 창 크기로 그린 그림(MSAA)을 읽어 와 PNG 로 쓰고 닫음. --panel 이면 판도 함께.

namespace yr {
    struct WindowCreationOptions;
}

namespace yr::hb {

    class HairBoard {
    public:
        static WindowCreationOptions windowOptions(int argc, char** argv);
        static void start(int argc, char** argv);
        static int exitCode();
    };
}

#endif // HB_APP_H_
