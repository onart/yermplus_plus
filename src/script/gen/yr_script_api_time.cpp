// 생성 파일(tools/yr_scripting --api, spec-51 JR4) — 고치지 말고 다시 생성하십시오(안내는 tools/yr_scripting/yr_scripting_api.h).
// 엔진 모듈 time: 해석 단위가 부를 수 있는 타입·칸·함수와 연결 함수.
#include "../yr_script_api.h"
#include "../../core/yr_type_id.h"
#include "../../core/yr_time.h"

namespace yr {
    constexpr ::yr::ScriptThunk YRSA_0 = ::yr::scriptapi::Thunk<static_cast<::yr::Duration (*)()>(&::yr::Duration::zero)>::get();
    constexpr ::yr::ScriptThunk YRSA_1 = ::yr::scriptapi::Thunk<static_cast<::yr::TimePoint (*)()>(&::yr::TimePoint::now)>::get();
    constexpr ::yr::ScriptThunk YRSA_2 = ::yr::scriptapi::Thunk<static_cast<::yr::TimePoint (*)(::yr::Duration)>(&::yr::TimePoint::sinceEpoch)>::get();
    constexpr ::yr::ScriptThunk YRSA_3 = ::yr::scriptapi::Thunk<static_cast<::yr::Duration (::yr::TimePoint::*)() const>(&::yr::TimePoint::sinceEpoch)>::get();
}

namespace yr {
    namespace {
    const ::yr::ScriptApiType TYPES[] = {
        { "yr::Duration", "class", "", sizeof(::yr::Duration), alignof(::yr::Duration), ::yr::scriptapi::TypeOf<::yr::Duration>::ops(), &::yr::typeId<::yr::Duration>, ::yr::scriptapi::TypeOf<::yr::Duration>::flags(false) },
        { "yr::TimePoint", "class", "", sizeof(::yr::TimePoint), alignof(::yr::TimePoint), ::yr::scriptapi::TypeOf<::yr::TimePoint>::ops(), &::yr::typeId<::yr::TimePoint>, ::yr::scriptapi::TypeOf<::yr::TimePoint>::flags(false) },
    };
    const ::yr::ScriptApiFunction FUNCTIONS[] = {
        { "yr::Duration", "zero", "Duration () noexcept", ::yr::YRSA_0, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::TimePoint", "now", "TimePoint () noexcept", ::yr::YRSA_1, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::TimePoint", "sinceEpoch", "TimePoint (Duration) noexcept", ::yr::YRSA_2, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::TimePoint", "sinceEpoch", "Duration () const noexcept", ::yr::YRSA_3, uint8_t(0 | 0) },
    };
    }

    extern const ScriptApiModule YRS_API_time;
    const ScriptApiModule YRS_API_time = { "time", TYPES, 2, nullptr, 0, FUNCTIONS, 4 };
}
