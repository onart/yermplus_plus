#include "yr_app.h"
#include "../platform/yr_gui.h"
#ifdef YR_GPU_TEST
#include "../../tests/gpu/yr_gputest.h"   // 시험 앱 타깃 yerm_gputest_<b> 만(src/CMakeLists.txt)
#elif defined(YR_TOOL)
#include "../../tool/ouroboros/yr_tool.h"  // 툴 목표 ouroboros_<b> 만(tool/ouroboros/ouroboros.cmake)
#elif defined(YR_HOST)
#include "../../tool/ouroboros/host/yr_host.h"  // 게임 호스트 yerm_host_<b> 만(동적 꼴, spec-17 T5)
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
#else
        WindowCreationOptions options{};
#endif
        if (!startApp(options)) { return 1; }
#ifdef YR_GPU_TEST
        GpuTest::start(argc, argv);   // 시험 틀: 블록을 돌리고 끝나면 창을 닫음
#elif defined(YR_TOOL)
        tool::Tool::start(argc, argv);
#elif defined(YR_HOST)
        tool::Host::start(argc, argv);
#endif
        boot();

#ifdef YR_GPU_TEST
        return GpuTest::exitCode();   // 웹은 boot() 가 바로 돌아오므로 뜻이 없음(G8d)
#elif defined(YR_TOOL)
        return tool::Tool::exitCode();
#elif defined(YR_HOST)
        return tool::Host::exitCode();
#else
        return 0;
#endif
    }
}
