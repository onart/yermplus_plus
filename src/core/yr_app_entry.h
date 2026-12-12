#ifndef YR_APP_ENTRY_H_
#define YR_APP_ENTRY_H_

// 바깥 앱의 들머리 걸이(spec-50 SM). 엔진을 서브모듈로 문 앱 리포가 cmake/YrApp.cmake 의 yr_add_app 으로 만든 앱에서
// yr_app_main.cpp 가 YR_APP 일 때 부릅니다(샘플의 LightLab·WaitClockApp 과 같은 꼴). 앱 소스가 셋을 정의합니다.
//   windowOptions  창을 만들기 전 argv 를 봄(크기·숨김 등).
//   start          창과 그래픽스가 준비된 뒤 앱 본체를 올림. 루프는 그 뒤 엔진이 돌림(Context::boot).
//   exitCode       끝난 뒤의 종료 코드. 웹은 boot 가 바로 돌아오므로 뜻이 없음.

namespace yr {
    struct WindowCreationOptions;
}

namespace yr::app {
    WindowCreationOptions windowOptions(int argc, char** argv);
    void start(int argc, char** argv);
    int exitCode();
}

#endif
