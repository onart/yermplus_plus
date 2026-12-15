// 생성 파일(tools/yr_scripting --api, spec-51 JR4) — 고치지 말고 다시 생성하십시오(안내는 tools/yr_scripting/yr_scripting_api.h).
// 엔진 모듈 log: 해석 단위가 부를 수 있는 타입·칸·함수와 연결 함수.
#include "../yr_script_api.h"
#include "../../core/yr_type_id.h"
#include "../../core/yr_log.h"

namespace yr {
    constexpr ::yr::ScriptThunk YRSA_0 = ::yr::scriptapi::Thunk<static_cast<uint32_t (*)()>(&::yr::debugAlertCount)>::get();
}

namespace yr {
    namespace {
    const ::yr::ScriptApiType TYPES[] = {
        { "yr::LogLevel", "enum", "", sizeof(::yr::LogLevel), alignof(::yr::LogLevel), ::yr::scriptapi::TypeOf<::yr::LogLevel>::ops(), &::yr::typeId<::yr::LogLevel>, ::yr::scriptapi::TypeOf<::yr::LogLevel>::flags(false) },
    };
    const ::yr::ScriptApiFunction FUNCTIONS[] = {
        { "", "yr::debugAlertCount", "uint32_t () noexcept", ::yr::YRSA_0, uint8_t(0 | 0) },
    };
    }

    extern const ScriptApiModule YRS_API_log;
    const ScriptApiModule YRS_API_log = { "log", TYPES, 1, nullptr, 0, FUNCTIONS, 1 };
}
