#ifndef LAB_APP_H_
#define LAB_APP_H_

// 라이팅 실험장(spec-27, 장부 LL)의 들머리 걸이. yr_app_main.cpp 가 YR_LIGHTLAB 일 때 부릅니다(툴 Tool·시험 GpuTest 와 같은 꼴).
//   windowOptions  창을 만들기 전 argv 를 봄(--size·--hidden).
//   start          본체(LabApp, lab_app.cpp)를 올림. 끝낼 때 스스로 지움.
//   exitCode       끝난 뒤의 종료 코드(0 성공, 1 준비 실패·인자 오류).
//
// 명령줄: [--size WxH] [--hidden] [--frames N] [--cycle N]
//   --frames N  N 프레임 그린 뒤 창을 닫음(스모크 — spec-27 축 8). 없으면 손으로 닫을 때까지.
//   --cycle N   길 순회(축 8): 고를 수 있는 길 조합(출력 × 그림자 × 클러스터 × MSAA × TAA)마다 스위치를 바꿔 N 프레임 뒤 세워졌는지 보고,
//               (GPU 측정이 켜져 있으면 — YR_GPU_PROFILE=1 — 재기 판: N 프레임 데움 뒤 1.1 초 더 돌고 [gpu-cycle] 줄, spec-29 GT ⑤a)
//               막힌 조합(잠금)은 셈만 함. 조합마다 버퍼 보기를 하나씩 돌아가며 바꾸고(그 길에 있는데 못 그리면 실패) 움직임을 켬.
//               다 돌면 창을 닫고, 못 세운 조합이나 디버그 알림이 있으면 종료 코드 1.
//   --hidden    창을 숨김(데스크톱만, android·웹은 무시).
//
// 손 조작(축 4, PC·web): 가운데 누른 채 마우스 = 고개, WASD 앞뒤·옆, Q·E 아래·위, Shift 빠르게, 휠 = 날기 속도(날 때)·거리(그 밖),
//   Alt + 왼쪽 끌기 = 궤도, 오른쪽 끌기 = 화면 이동, R = 처음 자리, V = vsync 켬/끔, Tab = 조절 판 숨김/보임. 조절 판 위의 입력은 카메라로 가지 않음.
//   (사용자 2026-11-21: 처음의 오른쪽 = 고개·가운데 = 이동을 맞바꿈 — spec-27 축 4 의 「오른쪽 누른 채 WASD」를 바꿈)

namespace yr {
    struct WindowCreationOptions;
}

namespace yr::lab {

    class LightLab {
    public:
        static WindowCreationOptions windowOptions(int argc, char** argv);
        static void start(int argc, char** argv);
        static int exitCode();
    };
}

#endif // LAB_APP_H_
