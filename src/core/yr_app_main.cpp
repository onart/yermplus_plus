#include "yr_app.h"
#include "yr_log.h"
#include "../platform/yr_gui.h"
#include "../platform/yr_storage.h"
#include <cstdlib>
#include <cstring>
#ifdef YR_GPU_TEST
#include "../../tests/gpu/yr_gputest.h"   // 시험 앱 타깃 yerm_gputest_<b> 만(src/CMakeLists.txt)
#elif defined(YR_TOOL)
#include "../../tool/ouroboros/yr_tool.h"  // 툴 목표 ouroboros_<b> 만(tool/ouroboros/ouroboros.cmake)
#elif defined(YR_HOST)
#include "../../tool/ouroboros/host/yr_host.h"  // 게임 호스트 yerm_host_<b> 만(동적 꼴, spec-17 T5)
#elif defined(YR_LIGHTLAB)
#include "../../samples/lightlab/lab_app.h"     // 라이팅 실험장 yerm_lightlab_<b> 만(samples/lightlab/lightlab.cmake, spec-27)
#elif defined(YR_VECTRACE)
#include "../../samples/vectrace/vt_app.h"      // 벡터 트레이스 앱 yerm_vectrace_<b> 만(samples/vectrace/vectrace.cmake, spec-43)
#elif defined(YR_LINEWARP)
#include "../../samples/linewarp/lw_app.h"      // 선 비틀기 앱 yerm_linewarp_<b> 만(samples/linewarp/linewarp.cmake, SI-H4)
#elif defined(YR_WAITCLOCK)
#include "../../samples/waitclock/wc_app.h"     // 대기 루프 견본 시계 yerm_waitclock_<b>·_busy_<b> 만(samples/waitclock/waitclock.cmake, spec-49)
#elif defined(YR_PLATFORMER)
#include "../../samples/platformer/pf_app.h"    // 플랫포머 견본 yerm_platformer_<b> 만(samples/platformer/platformer.cmake, spec-52 PH5)
#elif defined(YR_ROOM3D)
#include "../../samples/room3d/r3_app.h"        // 3D 방 견본 yerm_room3d_<b> 만(samples/room3d/room3d.cmake, spec-59 PJ5)
#elif defined(YR_HAIRBOARD)
#include "../../samples/hairboard/hb_app.h"     // 헤어 보드 yerm_hairboard_<b> 만(samples/hairboard/hairboard.cmake, spec-33 H1)
#elif defined(YR_APP)
#include "yr_app_entry.h"                         // 바깥 앱(앱 리포의 yr_add_app, cmake/YrApp.cmake, spec-50 SM) 만
#endif

// 앱 들머리(spec-17 T5 에서 yr_app.cpp 에서 나눔): 앱마다(일반·GPU 시험·툴·게임 호스트) 걸이를 고르고 boot 를 부릅니다. 동적 꼴에서는 엔진 DLL 이
// 아니라 각 exe 에 들어갑니다(Context 의 정적 데이터·tick 은 yr_app.cpp — 엔진 DLL). 정적 꼴에서는 둘 다 같은 exe 입니다.

namespace yr {
    int Context::appMain(int argc, char** argv) {
        (void)argc; (void)argv;
        GUIConfig cfg{};
        Window::configure(cfg);

#ifdef YR_GPU_TEST
        const WindowCreationOptions options = GpuTest::windowOptions(argc, argv);   // 시험 앱은 기본 숨김(--show 면 보임, spec-04o)
#elif defined(YR_TOOL)
        const WindowCreationOptions options = tool::Tool::windowOptions(argc, argv);  // 툴: 설정의 창 크기, --capture 면 숨김(spec-17)
#elif defined(YR_HOST)
        const WindowCreationOptions options = tool::Host::windowOptions(argc, argv);  // 게임 호스트(spec-17 T5)
#elif defined(YR_LIGHTLAB)
        const WindowCreationOptions options = lab::LightLab::windowOptions(argc, argv);  // 라이팅 실험장(spec-27)
#elif defined(YR_VECTRACE)
        const WindowCreationOptions options = vt::VectorTraceApp::windowOptions(argc, argv);  // 벡터 트레이스 앱(spec-43)
#elif defined(YR_LINEWARP)
        const WindowCreationOptions options = lw::LineWarpApp::windowOptions(argc, argv);  // 선 비틀기 앱(SI-H4)
#elif defined(YR_WAITCLOCK)
        const WindowCreationOptions options = wc::WaitClockApp::windowOptions(argc, argv);  // 대기 루프 견본 시계(spec-49)
#elif defined(YR_PLATFORMER)
        const WindowCreationOptions options = pf::PlatformerApp::windowOptions(argc, argv);  // 플랫포머 견본(spec-52 PH5)
#elif defined(YR_ROOM3D)
        const WindowCreationOptions options = r3::Room3DApp::windowOptions(argc, argv);  // 3D 방 견본(spec-59 PJ5)
#elif defined(YR_HAIRBOARD)
        const WindowCreationOptions options = hb::HairBoard::windowOptions(argc, argv);  // 헤어 보드(spec-33 H1)
#elif defined(YR_APP)
        const WindowCreationOptions options = app::windowOptions(argc, argv);  // 바깥 앱(spec-50 SM)
#else
        WindowCreationOptions options{};
#endif
#if defined(YR_PLATFORM_WINDOWS) && !defined(NDEBUG) && !defined(YR_GPU_TEST)
        // 디버그 알림 창(YR_DEBUG_ALERT): Windows 일반 실행만 겁니다. 시험(gputest 앱, 환경 변수 YR_TEST=1, 툴의 --capture·--batch·--mcp)은
        // 걸지 않아 로그만 남기고 계속합니다(디버거가 붙어 있으면 어디서나 그 자리에서 중단).
        {
#   if defined(_MSC_VER)
#       pragma warning(push)
#       pragma warning(disable: 4996)   // getenv: 읽기만
#   endif
            const char* test = std::getenv("YR_TEST");
#   if defined(_MSC_VER)
#       pragma warning(pop)
#   endif
            bool dialog = !(test && std::strcmp(test, "1") == 0);
#   if defined(YR_TOOL)
            dialog = dialog && tool::Tool::interactive();
#   endif
            if (dialog) { setDebugAlertDialog(showDebugAlertDialog); }
        }
#endif
        if (!startApp(options)) { return 1; }
        // 저장소 준비(spec-55 ST1) 뒤에 앱 start. web 은 IDBFS 첫 읽기가 끝난 나중 프레임에(그동안 루프는 빈 프레임), 다른 플랫폼은 바로.
        static int startArgc = 0;
        static char** startArgv = nullptr;
        startArgc = argc;
        startArgv = argv;
        detail::prepareStorage([] {
            const int argc = startArgc;
            char** const argv = startArgv;
            (void)argc; (void)argv;
#ifdef YR_GPU_TEST
        GpuTest::start(argc, argv);   // 시험 틀: 블록을 돌리고 끝나면 창을 닫음
#elif defined(YR_TOOL)
        tool::Tool::start(argc, argv);
#elif defined(YR_HOST)
        tool::Host::start(argc, argv);
#elif defined(YR_LIGHTLAB)
        lab::LightLab::start(argc, argv);
#elif defined(YR_VECTRACE)
        vt::VectorTraceApp::start(argc, argv);
#elif defined(YR_LINEWARP)
        lw::LineWarpApp::start(argc, argv);
#elif defined(YR_WAITCLOCK)
        wc::WaitClockApp::start(argc, argv);
#elif defined(YR_PLATFORMER)
        pf::PlatformerApp::start(argc, argv);
#elif defined(YR_ROOM3D)
        r3::Room3DApp::start(argc, argv);
#elif defined(YR_HAIRBOARD)
        hb::HairBoard::start(argc, argv);
#elif defined(YR_APP)
        app::start(argc, argv);
#endif
#if defined(YR_PLATFORM_WEB)
            wake();   // 대기 꼴 루프(spec-49)가 잠들어 있어도 web 에서 늦게 시작한 앱이 첫 프레임을 받게
#endif
        });
        boot();

#ifdef YR_GPU_TEST
        return GpuTest::exitCode();   // 웹은 boot() 가 바로 돌아오므로 뜻이 없음(G8d)
#elif defined(YR_TOOL)
        return tool::Tool::exitCode();
#elif defined(YR_HOST)
        return tool::Host::exitCode();
#elif defined(YR_LIGHTLAB)
        return lab::LightLab::exitCode();
#elif defined(YR_VECTRACE)
        return vt::VectorTraceApp::exitCode();
#elif defined(YR_LINEWARP)
        return lw::LineWarpApp::exitCode();
#elif defined(YR_WAITCLOCK)
        return wc::WaitClockApp::exitCode();
#elif defined(YR_PLATFORMER)
        return pf::PlatformerApp::exitCode();
#elif defined(YR_ROOM3D)
        return r3::Room3DApp::exitCode();
#elif defined(YR_HAIRBOARD)
        return hb::HairBoard::exitCode();
#elif defined(YR_APP)
        return app::exitCode();
#else
        return 0;
#endif
    }
}
