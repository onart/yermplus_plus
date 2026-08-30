#include <game-activity/native_app_glue/android_native_app_glue.h>

#include "core/yr_app.h"

// GameActivity의 native_app_glue가 이 함수를 호출합니다.
// 로드할 .so 이름은 매니페스트의 android.app.lib_name이 결정하고, 그 값은
// gradle product flavor(vulkan / gles3)가 채웁니다.
extern "C" void android_main(android_app* app) {
    yr::appMain(0, nullptr);

    // 이벤트를 소비하지 않으면 ANR이 납니다. 아직 렌더링이 없으므로 최소 루프만 돌립니다.
    while (!app->destroyRequested) {
        android_poll_source* source = nullptr;
        int events = 0;
        if (ALooper_pollOnce(-1, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0) {
            if (source) { source->process(app, source); }
        }
    }
}
