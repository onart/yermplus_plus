#ifndef YR_TOOL_H_
#define YR_TOOL_H_

// 저작도구 우로보로스(spec-17, T1 툴 바탕 + T2 장 편집). 목표 ouroboros_<백엔드>(Windows 의 vulkan·d3d11·d3d12)와 게임마다 툴 exe
// ouroboros_<게임>_<백엔드>(yr_add_ouroboros)에만 들어갑니다(tool/ouroboros/ouroboros.cmake).
//
// 흐름: yr_app.cpp 가 YR_TOOL 일 때 창을 만들기 전에 Tool::windowOptions(argc, argv), boot() 앞에서 Tool::start(argc, argv) 를 부르고,
//   끝나면 Tool::exitCode() 를 돌려줍니다(GPU 시험 틀과 같은 꼴).
//
// 창 하나(축 8): 윗줄(프로젝트 경로 입력칸·[Open]·[New]·최근 프로젝트 드롭다운·프로젝트 이름) + 도킹 자리(분할선·탭 묶음).
//   패널 넷 — 노드 트리(tree, 빈 것)·인스펙터(빈 것)·뷰포트(화면 밖 패스, 지우기 색만)·로그(yr_log 받는 쪽, 수준별 거르기).
//   배치·창 크기·최근 프로젝트·로그 거르기는 툴 설정(yr_tool_settings.h)에 두고, 배치가 바뀔 때(DOCK·분할선·탭 고름)와 끝낼 때 씁니다.
//   프로젝트(yr_tool_project.h)는 명령줄이나 윗줄로 엽니다. OS 파일 대화상자는 쓰지 않습니다(축 9).
// 장 편집(T2): 장 줄(assets 의 .yrstage 목록·경로 입력칸·[New stage]·[Save])로 장을 열고(yr_tool_stage.h), 노드 트리(끌어 옮기기·
//   [Add node]·[Remove]·Del)·인스펙터(yr_tool_inspector.h)·뷰포트(yr_tool_view.h)로 고칩니다. 편집은 명령(yr_tool_command.h)이고
//   Ctrl+Z 되돌리기, Ctrl+Y·Ctrl+Shift+Z 다시 하기, Ctrl+S 저장입니다. 제목 표시줄에 장 경로와 저장 뒤 바뀜(*).
//   탐색기에서 인스펙터의 애셋 칸에 파일을 끌어다 놓으면 assets 기준 경로로 넣습니다(Window::takeDroppedFiles).
//
// 명령줄: ouroboros_<b>.exe [프로젝트 경로] [--settings <파일>] [--size WxH] [--capture <out>] [--frames N] [--stage <assets 안 경로>]
//         [--select <노드 경로>]
//   --stage     프로젝트를 연 뒤 그 장을 엶(프로젝트가 있어야 함).   --select  장을 연 뒤 그 경로의 노드를 고름(캡처 배치용).
//   --settings  설정 파일(기본 %APPDATA%/yerm/ouroboros.json).   --size  창 크기(기본 설정의 창 크기).
//   --capture   숨긴 창(G8e)으로 띄워 UI 를 화면 밖 패스(--size, 기본 1280x720)에 그리고 N 번째 프레임(--frames, 기본 3)을 읽어
//               <out>.yrimg·<out>.png 로 쓴 뒤 자기 검사(뷰포트 가운데 = 지우기 색 — 장을 열었으면 왼쪽 위 = 지우기 색·가운데 ≠ 지우기 색,
//               분할선 손잡이 가운데 = 손잡이 색, 윗줄 = 바탕색)를 하고
//               끝냅니다. 설정은 읽기만 합니다(쓰지 않음). 로그 패널은 백엔드마다 같은 그림이 되게 엔진 로그 대신 수준마다 견본 한 줄을
//               보입니다(엔진 로그는 콘솔로만). GPU 시험 잠금은 잡지 않으므로 tools/yr_gpulock 으로 감싸 돌립니다(tests/tool/capture.bat).
// 종료 코드: 0 성공, 1 틀 실패(인자·생성·읽기), 2 캡처 자기 검사 실패.
//
// CLI·MCP(T7, 축 12 — 요청 꼴은 yr_tool_request.h):
//   --project <폴더>      위치 인자와 같음(둘 다 받음).
//   --batch <파일 | ->    숨긴 창으로 떠 프로젝트(와 --stage)를 열고 요청 줄(JSONL)을 하나씩 처리 — 답은 stdout 에 JSON 한 줄씩, 로그는
//                         stderr. 첫 실패에서 멈춤(--keep-going 이면 끝까지). 저장했으면 끝에 그 프로젝트의 열린 툴에 바뀜 신호(파이프가
//                         없으면 조용히). 종료 코드 0 모두 성공, 1 요청 실패 있음, 2 명령줄·시작 오류.
//   --attach              --batch 의 요청을 그 프로젝트의 열린 툴에 파이프로(창·GPU 없이). 툴이 없으면 종료 코드 3.
//   --mcp                 MCP stdio 서버(yr_tool_mcp.h). 툴이 떠 있으면 파이프 다리, 없으면 스스로 숨긴 창으로 처리(stdin 이 닫히면 끝).
//   --hidden              보통 툴을 숨긴 창으로(파이프를 엶 — 시험용).
// 게임 코드(T5, 축 6 — yr_tool_game.h): 장 줄의 [Build](F7)·[Run](F5)·[Stop](Shift+F5), 로그 패널 옆 Game 탭(게임 프로세스 출력).
//   동적 꼴 툴(ouroboros_<b>, YERM_ENGINE_DLL)은 "dynamic" 프로젝트를 열면 지어 둔 게임 DLL(<프로젝트>/build/game_<b>_<형태>/
//   yerm_game_<b>.txt 가 가리킴)을 올리고, Build 는 code/ 를 VS 로 지은 뒤 내리기 → 올리기(장 닫기 → 두 tick → 내리기 → 올리기 → 장 다시
//   열기, 저장 안 한 변경이 있으면 한 번 물음). Run 은 장을 저장하고 yerm_host_<b>(동적) 또는 프로젝트 "gameExe"(정적)를 띄움.
//   정적 꼴 툴은 링크된 게임 등록을 쓰고 Build 는 알림만. 상태는 query.status 의 "game"(CLI·MCP 에 빌드·올리기·실행 op 는 없음, 12-5).
// 열린 툴은 설정 "external"."accept" 가 켜져 있으면 프로젝트마다 파이프(yr_tool_pipe.h)를 열고, 받은 요청은 프레임 맨 앞에서 처리합니다.
// 상태 표시줄(장 줄 오른쪽)에 붙은 클라이언트 수, 그 왼쪽에 알림 띠(덮지 않은 바깥 바뀜 등).

#include "../../src/platform/yr_gui.h"

namespace yr::tool {

    class Tool {
    public:
        /// 창을 만들기 전에 명령줄과 설정 파일(창 크기)을 봅니다. --capture 면 숨긴 창입니다.
        static WindowCreationOptions windowOptions(int argc, char** argv);
        /// 툴의 Updatee 를 올립니다(창을 닫으면 스스로 정리). 인자가 틀렸으면 첫 tick 에 알리고 창을 닫습니다.
        static void start(int argc, char** argv);
        /// 사람이 다루는 실행인가(--capture·--batch·--mcp 가 아님). windowOptions 뒤에 씁니다 — 아니면 디버그 알림 창을 걸지 않음(yr_app_main.cpp).
        static bool interactive();
        static int exitCode();
    };
}

#endif // YR_TOOL_H_
