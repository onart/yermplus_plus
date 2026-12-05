#ifndef VT_APP_H_
#define VT_APP_H_

// 벡터 트레이스 앱(spec-43 VT2)의 들머리 걸이. yr_app_main.cpp 가 YR_VECTRACE 일 때 부릅니다(실험장 LightLab 과 같은 꼴).
//   windowOptions  창을 만들기 전 argv 를 봄(--size·--hidden).
//   start          본체(VtApp, vt_app.cpp)를 올림. 끝낼 때 스스로 지움.
//   exitCode       끝난 뒤의 종료 코드(0 성공, 1 준비 실패·인자 오류·--input 을 못 땀).
//
// 명령줄: [--size WxH] [--hidden] [--frames N] [--input 파일] [--smooth F]
//   --input 파일  시작할 때 그 그림을 엶(스모크 — 시스템 파일 고르기 없이). 못 열거나 못 따면 종료 코드 1.
//   --frames N    N 프레임 그린 뒤 창을 닫음. 없으면 손으로 닫을 때까지.
//   --smooth F    매끄러움 처음 값(0~1).
//   --hidden      창을 숨김(데스크톱만).
//
// 손 조작: 미리보기 위에서 왼쪽 끌기(터치 한 손가락) = 옮기기, 휠(두 손가락 벌리기) = 확대·축소, 두 번 누름 = 맞춤.
//   PC 는 그림 파일을 창에 끌어다 놓아도 엽니다.

namespace yr {
    struct WindowCreationOptions;
}

namespace yr::vt {

    class VectorTraceApp {
    public:
        static WindowCreationOptions windowOptions(int argc, char** argv);
        static void start(int argc, char** argv);
        static int exitCode();
    };
}

#endif // VT_APP_H_
