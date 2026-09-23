#include "yr_gui.h"
#include "../core/yr_log.h"

#include <emscripten.h>
#include <emscripten/html5.h>

// Web (emscripten) 구현. CMake 가 이 파일만 고르므로, 다른 플랫폼으로 새어 들어오면
// 링크 단계가 아니라 여기서 바로 걸립니다.
#if !(defined(YR_PLATFORM_WEB))
#   error "yr_gui_web.cpp 은 Web (emscripten) 전용입니다. src/gui/sources.cmake 의 플랫폼 선택을 확인하십시오."
#endif

namespace yr {

}
