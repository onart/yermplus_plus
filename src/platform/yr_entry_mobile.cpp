#include <game-activity/native_app_glue/android_native_app_glue.h>

#include "../core/yr_app.h"

namespace yr
{
    void setAndroidApp(void*);
} // namespace yr

// GameActivity의 native_app_glue가 이 함수를 호출합니다.
// 로드할 .so 이름은 매니페스트의 android.app.lib_name이 결정하고, 그 값은
// gradle product flavor(vulkan / gles3)가 채웁니다.
extern "C" void android_main(android_app* app) {
    yr::setAndroidApp(app);
    yr::Context::appMain(0, nullptr);
}
