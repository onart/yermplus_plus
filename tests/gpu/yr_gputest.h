#ifndef YR_GPUTEST_H_
#define YR_GPUTEST_H_

// GPU 시험 틀(spec-04n G8c). 시험 앱 타깃 yerm_gputest_<backend> 에만 들어갑니다(src/CMakeLists.txt).
//
// 흐름: yr_app.cpp 가 YR_GPU_TEST 일 때 boot() 앞에서 GpuTest::start(argc, argv) 를 부르고, 끝나면 GpuTest::exitCode() 를 돌려줍니다.
//   틀은 블록 하나를 만들고, 블록이 고른 구성(passOptions)에 명령줄 크기를 넣어 오프스크린 패스 노드를 만들어 setup 에 줍니다.
//   그 노드가 싱크이고 틀이 매 프레임 run(Context::frameSN) 합니다. 화면 노드(PresentGraph)는 만들지 않습니다(창은 열되 찍지 않음).
//   찍을 프레임(--frames)이면 run 전에 copyColorAfter(·copyDepthAfter) 를 걸고, run 뒤 같은 tick 에 readback 을 요청합니다.
//   결과는 <out>/<block>_<backend>_f<frame>.yrimg·.png(깊이는 _depth 를 붙임)로 쓰고 블록의 check 에 넘깁니다.
//   찍을 프레임이 다 지나고 읽기가 다 오고 블록이 busy 가 아니면 창을 닫습니다.
//
// 명령줄: --block <이름> [--size WxH] [--frames a,b,...] [--out <디렉터리>] [--show] [--env NAME=VALUE]... [--stage-pack <팩>] [--gpu-capture <프레임>] [--gpu-capture-recent <수>] | --list
//   --env 는 블록이 읽는 환경 변수를 블록을 만들기 전에 둡니다(android 인텐트·웹 쿼리로도 넘김, 값에 공백 없이).
//   [--stage-pack <file.yrpack>] 블록을 만들기 전에 붙이는 파일 팩. 팩은 붙인 순서로 찾으므로 블록이 붙이는 내장 팩(장·머티리얼)보다 먼저
//     보입니다 — testrec 이 tests/gpu/stages 를 yr_pack 으로 그 자리에서 구워 넘겨, 장만 바뀌면 시험 앱을 다시 빌드하지 않습니다(spec-23 TR).
//   [--gpu-capture <프레임>] 그 프레임의 tick 전체를 잡아 <out>/<block>_<backend>_f<프레임>.gpucapture.json 으로(spec-65 FC, --frames 의 마지막 이하).
//     캡처 스위치를 끈 판이거나 모듈이 없으면 틀 실패(1).
//   [--gpu-capture-recent <수>] 최근 <수> 프레임의 명령 목록을 돌려 두고, 실패(종료 코드 1·2)면 <out>/<block>_<backend>.recent.gpucapture.json 으로.
//   기본 크기 640x360, 기본 프레임 "10", 기본 출력 디렉터리 "."(있어야 함). 프레임은 1 부터 셉니다(setup 다음 tick 이 1).
//   창은 기본으로 숨깁니다(데스크톱, spec-04o G8e). --show 면 보입니다. 창은 GpuTest::windowOptions 가 argv 를 먼저 보고 정합니다.
//   GPU 시험 상호 배제(spec-04p G8f, yr_gputest_lock.h): 데스크톱 시험 앱은 windowOptions 에서 창·그래픽스보다 먼저 잠금을 잡고 프로세스 끝에 놓습니다.
//     기본은 배타(성능 측정·손으로 돌림), --lock-shared 면 공유(동작 시험 — 동작끼리 함께, 배타만 막음). testrec 은 suite 에 perf 가 없는 시험에 --lock-shared 를 넘깁니다.
//     다른 시험이 쥐고 있으면 "waiting" 을 한 번 출력하고 기다립니다. 요약 줄에 lock=shared|exclusive lock_wait_ms=N(또는 lock=parent)을 붙입니다.
//     [--lock-timeout <초>] 기다림 상한(기본 600, 0..86400). 넘으면 틀 실패(1).
//     [--no-wait]           쥔 프로세스가 있으면 기다리지 않고 바로 틀 실패(1).
//     [--lock-shared]       공유로 잡음(동작 시험).
//     환경 YR_GPULOCK_HELD=1(yr_gpulock 이 자식에 두는 표지, 손으로 켜지 않음)이면 잡지 않습니다. android·웹은 이 인자들을 받고 무시합니다.
// 종료 코드: 0 성공, 1 틀 실패(인자·생성·읽기 실패·시간 넘김), 2 블록 검사 실패(check 가 false).
// 그리지 않은 부분(spec-23 TR): 블록이 찍는 그림의 일부·전부를 그리지 못하면 까닭을 틀에 알립니다 — 요약 줄 끝에 skip=<기능>[,…]·notimpl=<무엇>[,…].
//   GpuTest::skipped(기능): 장치·API 에 그 기능이 없음(기능 질의가 거짓이고 만들기가 UNSUPPORTED). testrec 은 그 실행의 그림을 픽셀 비교하지 않고
//     거절 계약은 종료 코드로 봄(나머지 물체는 그것을 그리는 다른 시험을 믿음).
//   GpuTest::notImplemented(무엇): 그 백엔드에 우리가 아직 만들지 않음. testrec 은 not tested 로 적고 픽셀 비교하지 않음.
//   기능 질의가 참인데 만들기가 실패하면 알리지 않고 실패(1·2)로 둡니다 — 알리지 않은 채 물체가 빠지면 그림 비교가 잡습니다.
//
// 플랫폼 배관(G8d):
//   PC      명령줄 그대로, 파일은 --out 에 씀(scripts/gputest.bat·.sh).
//   웹      인자는 URL 쿼리 ?yr_args=... 하나(공백으로 자름). 파일은 시험 서버(scripts/gputest_server.py)로 비동기 fetch POST 하고,
//           다 보낸 뒤 /gputest/exit?code=N 을 보내고 창을 닫습니다(scripts/gputest_web.bat·.sh).
//   android 인자는 인텐트 extra 문자열 yr_args(yr_entry_mobile.cpp 가 읽음), --out 이 없으면 앱 외부 파일 폴더의 gputest/.
//           종료 코드는 돌려줄 수 없으므로 <out>/gputest_exit.txt(첫 줄 코드, 둘째 줄 요약)를 남깁니다(scripts/gputest_android.bat·.sh).
//
// 블록 등록: yr_gputest_blocks.cpp 의 표(GpuTest::blocks)에 손으로 적습니다. 자기 등록은 없습니다.

#include "../../src/core/yr_gfx_pass.h"
#include "../../src/platform/yr_gui.h"

#include <cstdint>

namespace yr {

    /// 장면 블록 하나. 틀이 만들고(표의 생성 함수) 끝에 지웁니다(창을 닫기 전, Graphics::free 전).
    class GpuTestBlock {
    public:
        virtual ~GpuTestBlock() = default;
        /// 찍을 패스의 구성. 틀이 width·height(명령줄)와 color[0].copySource 를 덮어씁니다.
        /// depth.format 이 있고 depth.copySource 이면 깊이도 찍습니다. 기본은 RGBA8_UNORM 색 하나(검정 지움).
        virtual RenderPassCreationOptions passOptions() const;
        /// 틀이 만든 노드에 장면을 붙입니다(기록 콜백·선행). false 면 틀 실패(종료 코드 1).
        virtual bool setup(PassGraph& target) = 0;
        /// 매 프레임 노드를 run 하기 전(tick). frame 은 1 부터.
        virtual void update(uint32_t frame) { (void)frame; }
        /// 찍은 프레임의 색 읽기 결과(콜백 안, data 는 이 안에서만 유효). false 면 블록 검사 실패(종료 코드 2). 로그는 블록이 남깁니다.
        virtual bool check(uint32_t frame, const ReadbackResult& color) { (void)frame; (void)color; return true; }
        /// 깊이를 찍었으면 그 결과(D32_FLOAT).
        virtual bool checkDepth(uint32_t frame, const ReadbackResult& depth) { (void)frame; (void)depth; return true; }
        /// 블록이 스스로 낸 일(자기 읽기 등)이 남았으면 true. 틀은 false 가 될 때까지 끝내지 않습니다(시간 넘김까지).
        virtual bool busy() const { return false; }
        /// 블록 자기 검사가 실패했으면 false(check 밖에서 본 것, 예: 자기 읽기). 끝날 때 한 번 묻습니다.
        virtual bool passed() const { return true; }
    };

    class GpuTest {
    public:
        using Factory = GpuTestBlock* (*)();
        struct Entry {
            const char* name;
            const char* description;
            Factory create;
        };
        /// 등록 표(yr_gputest_blocks.cpp). 끝은 name 이 nullptr 인 칸.
        static const Entry blocks[];

        /// 메인 창을 만들기 전에(yr_app.cpp) argv 에서 창 옵션만 봅니다. 기본은 숨김이고 --show 가 있으면 보입니다.
        /// 다른 인자는 보지 않고 잘못된 인자도 탓하지 않습니다(그것은 start 가 함). 웹·android 는 hidden 을 무시합니다.
        /// 잠금 인자(--lock-timeout·--no-wait·--no-lock)도 여기서 보고 GPU 시험 잠금을 잡습니다(spec-04p). 못 잡거나 --lock-timeout 값이
        /// 틀리면 이유를 출력하고 std::exit(1) 합니다(아직 아무것도 만들지 않았음).
        static WindowCreationOptions windowOptions(int argc, char** argv);
        /// 명령줄을 읽고 틀의 Updatee 를 올립니다. 인자가 틀렸거나 --list 여도 Updatee 를 올리고 첫 tick 에 창을 닫습니다.
        static void start(int argc, char** argv);
        /// 끝난 뒤의 종료 코드.
        static int exitCode();
        /// 장치·API 에 없는 기능이라 그림의 일부·전부를 그리지 않음(요약 줄 skip=). feature 는 공백 없는 이름(예: "RAY_QUERY").
        static void skipped(const char* feature);
        /// 이 백엔드에 아직 만들지 않아 그리지 않음(요약 줄 notimpl=). what 은 공백 없는 이름.
        static void notImplemented(const char* what);
    };
}

#endif
