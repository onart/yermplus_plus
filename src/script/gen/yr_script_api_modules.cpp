// 생성 파일(tools/yr_scripting --api, spec-51 JR4) — 고치지 말고 다시 생성하십시오.
#include "../yr_script_api.h"

namespace yr {
    extern const ScriptApiModule YRS_API_core;
    extern const ScriptApiModule YRS_API_time;
    extern const ScriptApiModule YRS_API_math;
    extern const ScriptApiModule YRS_API_log;
    extern const ScriptApiModule YRS_API_scene;
    extern const ScriptApiModule YRS_API_asset;
    extern const ScriptApiModule YRS_API_gltf;
    extern const ScriptApiModule YRS_API_physics2d;
    extern const ScriptApiModule YRS_API_physics3d;

    const ScriptApiModule* const* scriptApiModules(uint32_t* count) {
        static const ScriptApiModule* const LIST[] = { &YRS_API_core, &YRS_API_time, &YRS_API_math, &YRS_API_log, &YRS_API_scene, &YRS_API_asset, &YRS_API_gltf, &YRS_API_physics2d, &YRS_API_physics3d };
        *count = 9;
        return LIST;
    }
}
