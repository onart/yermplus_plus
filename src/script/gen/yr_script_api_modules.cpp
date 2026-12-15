// 생성 파일(tools/yr_scripting --api, spec-51 JR4) — 고치지 말고 다시 생성하십시오.
#include "../yr_script_api.h"

namespace yr {
    extern const ScriptApiModule YRS_API_core;
    extern const ScriptApiModule YRS_API_time;
    extern const ScriptApiModule YRS_API_math;
    extern const ScriptApiModule YRS_API_log;
    extern const ScriptApiModule YRS_API_scene;
    extern const ScriptApiModule YRS_API_asset;

    const ScriptApiModule* const* scriptApiModules(uint32_t* count) {
        static const ScriptApiModule* const LIST[] = { &YRS_API_core, &YRS_API_time, &YRS_API_math, &YRS_API_log, &YRS_API_scene, &YRS_API_asset };
        *count = 6;
        return LIST;
    }
}
