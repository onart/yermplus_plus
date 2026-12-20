// 빌드 옵션으로 꺼진 엔진 모듈의 빈 API 표(spec-59 PJ2). 생성 파일 gen/yr_script_api_modules.cpp 는 엔진 모듈 표(src/yr_modules.json)의
// 모듈을 모두 목록에 넣으므로, 옵션(YERM_PHYSICS2D·YERM_PHYSICS3D·YERM_GLTF_IMPORT)이 꺼져 그 모듈의 생성 표(gen/yr_script_api_<모듈>.cpp —
// 연결 함수가 모듈 소스를 부름)를 짓지 않을 때 같은 이름의 빈 모듈을 여기서 둡니다. 해석 단위가 그 모듈을 use 하면 이름을 못 찾아 컴파일 오류.
#include "yr_script_api.h"

namespace yr {
#if !defined(YR_PHYSICS2D)
    extern const ScriptApiModule YRS_API_physics2d;
    const ScriptApiModule YRS_API_physics2d = { "physics2d", nullptr, 0, nullptr, 0, nullptr, 0 };
#endif
#if !defined(YR_PHYSICS3D)
    extern const ScriptApiModule YRS_API_physics3d;
    const ScriptApiModule YRS_API_physics3d = { "physics3d", nullptr, 0, nullptr, 0, nullptr, 0 };
#endif
#if !defined(YR_GLTF_IMPORT)
    extern const ScriptApiModule YRS_API_gltf;
    const ScriptApiModule YRS_API_gltf = { "gltf", nullptr, 0, nullptr, 0, nullptr, 0 };
#endif
}
