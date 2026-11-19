#ifndef YR_HOST_H_
#define YR_HOST_H_

// 게임 호스트(동적 꼴, spec-17 T5 P6). 목표 yerm_host_<백엔드>(tool/ouroboros/ouroboros.cmake — YERM_ENGINE_DLL 일 때만): 엔진 DLL 을 쓰는
// 작은 exe 가 게임 DLL 을 올리고 장 하나를 자기 창에서 돌립니다. 툴의 "Run"(F5)이 띄우고, 출력(엔진 로그)은 툴의 Game 탭으로 갑니다.
//
// 흐름: yr_app_main.cpp 가 YR_HOST 일 때 창을 만들기 전에 Host::windowOptions(argc, argv), boot() 앞에서 Host::start(argc, argv) 를 부르고,
//   끝나면 Host::exitCode() 를 돌려줍니다(툴·GPU 시험 틀과 같은 꼴).
//
// 명령줄: yerm_host_<b>.exe <프로젝트 폴더> --stage <assets 안 장 경로> [--game <게임 DLL>] [--frames N] [--size WxH] [--hidden]
//   --game    게임 DLL(원본 경로 — 임시 이름으로 복사해 올림, yr_tool_game.h). 없으면 빌트인 부품만.
//   --frames  N 프레임을 그린 뒤 끝냄(시험용 — 기본은 창을 닫을 때까지).   --size  창 크기(기본 1280x720).   --hidden  숨긴 창(시험용).
// 등록표는 빌트인 → 게임 부품이고 편집 표식이 없어(툴과 다름) 부품의 update·onReady 가 돕니다. 장은 프로젝트 assets/ 의 낱개 .yrstage 를
// 읽고 assets/ 아래 *.yrpack 을 붙입니다(툴과 같은 길 — StageDoc). 카메라는 장의 첫 Camera(없으면 툴의 기본 카메라 자리, StageView).
// 로그: "[host] ..." 줄(시작·장·프레임 끝). 종료 코드 0 성공, 1 인자·시작·장 읽기 실패.
// 게임 DLL 은 끝날 때 내리지 않습니다(엔진의 Manager 마무리가 종료 콜백 뒤 — 사본 폴더는 툴이 프로세스가 끝난 뒤 지움).
//   --capture <png>  --frames N(없으면 3) 프레임째의 장 보기를 PNG 로 쓰고 끝냄(시험용 — 쓰지 못하면 종료 코드 1).
//
// 내보낸 꼴(spec-17 T8 P2 — YR_EXPORT_GAME, 정적 꼴 게임 exe yerm_export_game: ouroboros.cmake 의 yr_add_game_exe): 프로젝트 인자 없이
//   <게임>.exe [--frames N] [--size WxH] [--hidden] [--capture <png>]
// exe 옆 game.json {"name","stage","backend"} 을 읽어 창 제목 = name, 장 = exe 옆 assets/ 기준 stage. 게임 부품은 링크된
// yr::game::registerParts(게임 DLL 을 올리지 않음). game.json 이 없거나 틀리면 종료 코드 1.

#include "../../../src/platform/yr_gui.h"

namespace yr::tool {

    class Host {
    public:
        static WindowCreationOptions windowOptions(int argc, char** argv);
        static void start(int argc, char** argv);
        static int exitCode();
    };
}

#endif // YR_HOST_H_
