#ifndef HB_APP_H_
#define HB_APP_H_

// 헤어 보드(spec-33 H1 — 헤어의 뭉침·합침(H1)과 움직임(H2)을 돌려 보며 매개를 바꿔 보는 손 앱)의 들머리 걸이. yr_app_main.cpp 가 YR_HAIRBOARD 일 때 부릅니다.
//   windowOptions  창을 만들기 전 argv 를 봄.
//   start          본체(BoardApp, hb_app.cpp)를 올림. 끝낼 때 스스로 지움.
//   exitCode       끝난 뒤의 종료 코드(0 성공, 1 준비 실패·인자 오류).
//
// 손 조작: 왼쪽 끌기 = 돌리기, 오른쪽 끌기 = 옮기기, 가운데 끌기 = 머리 돌리기, 휠 = 다가가기, F = 처음 보기, Tab = 판 숨김/보임.
//
// 명령줄: [--size WxH] [--hidden] [--frames N] [--view shaded|merge|clumps|roots] [--preset plain|toon|anime|paint[-light]] [--yaw 도] [--pitch 도] [--dist D] [--set 키=값]...
//         [--load 파일.yrhair] [--save 파일.yrhair] [--limits none|hat|body|hatbody|hand [--limits-on 초] [--limits-off 초]] [--cover none|picture|mask]
//         [--toon] [--look engine|dye|mix](색을 정하는 셰이더 — dye 는 보드의 것) [--outline none|shell|screen] [--set pixel=4](픽셀아트 — 픽셀 하나의 크기)
//         [--style down|pony|low|halfup|twin] [--bangs none|curtain|full|side]
//         [--crowd N [--together] [--draw-every N] [--sim-every N] [--tile PX]] [--gpu](재기용 — 머리 여럿, GPU 측정)
//         android 는 인텐트 extra yr_args 로 같은 인자를 넘김(-Pyrhairboard)
//         [--motion still|turn|nod|tilt|walk|jump] [--move 초] [--shot 파일.png [--at 초] [--clip 장수] [--panel]]
//         [--head model|plain]
//   --head  머리: 사람 모델(기본, hb_model.h — 두피가 그 겉면을 따름) · 타원체.
//   --set   조절 판의 수 하나를 처음 값으로(키는 hb_app.cpp 의 KNOBS 표).
//   --load  머리 스타일(HairStyleAsset)을 읽어 시작. 뒤에 오는 --set·--style·--bangs 는 그 위에 덮음. --save 는 기른 머리를 씀(판의 「파일」과 같음).
//   --shot  판 없이 헤어만 창 크기로 그린 그림(MSAA)을 읽어 와 PNG 로 쓰고 닫음. --panel 이면 판도 함께.
//           --at 은 찍기 전에 보낼 시간, --clip 은 1/30 초마다 이어 찍을 장수(이름 끝에 _000 부터).
//   --move  머리를 이만큼(초)만 움직이고 처음 자리로 돌려 멈춤.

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
