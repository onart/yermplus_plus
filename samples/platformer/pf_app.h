#ifndef PF_APP_H_
#define PF_APP_H_

// 플랫포머 견본(spec-52 PH5)의 들머리 걸이. yr_app_main.cpp(·yr_entry_mobile.cpp)가 YR_PLATFORMER 일 때 부릅니다(waitclock 과 같은 꼴).
// 게임은 pf_game.h. 타일을 그리고 그 위에 물리 디버그 그리기(모양·접점, G 키로 켜고 끔)를 얹습니다.
//
// 명령줄: [--size WxH] [--hidden] [--frames N] [--script] [--record FILE | --replay FILE]
//   웹은 URL 쿼리 ?yr_args=... , android 는 인텐트 extra yr_args(공백으로 자름).
//   --frames N     N 프레임 뒤 닫음.
//   --script       보기 각본(buildDemoScript)을 합성 입력으로 넣음(실제 입력은 막음). 끝나면 닫음.
//   --record FILE  창에 들어간 입력(실제·합성)을 녹화하고 프레임마다 자세 해시를 남겨, 닫을 때 FILE 에 씀(PC 만).
//   --replay FILE  FILE 의 입력을 녹화 때의 dt 열로 재생(실제 입력은 막음)하고 프레임마다 자세 해시를 맞대어, 끝나면 닫음(PC 만).
// 요약 줄: "[platformer] mode=<play|record|replay> frames=<n> steps=<s> jumps=<j> drops=<d> hash=<마지막 해시>" — replay 는 뒤에
//   " matched=<같은 프레임 수>/<녹화 프레임 수> first_diff=<처음 다른 프레임, 없으면 -1>".
// 종료 코드: 0 성공, 1 준비·인자·파일 오류, 2 재생 해시가 다름.
// 녹화 파일: "PFR1"(4 바이트) + 프레임 수 n(u32) + 해시 n 개(u64) + InputRecording::save 바이트(작은 끝).

namespace yr {
    struct WindowCreationOptions;
}

namespace yr::pf {

    class PlatformerApp {
    public:
        static WindowCreationOptions windowOptions(int argc, char** argv);
        static void start(int argc, char** argv);
        static int exitCode();
    };
}

#endif // PF_APP_H_
