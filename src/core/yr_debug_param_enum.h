#ifndef YR_DEBUG_PARAM_ENUM_H_
#define YR_DEBUG_PARAM_ENUM_H_

// Debug Parameter 의 열거형 드롭다운 이름(spec-11 Q10, magic_enum v0.9.8). get<E, UiDropdown>·set<E, UiDropdown> 을 부르는 번역 단위만
// 이 헤더를 넣습니다 — magic_enum 이 <array>·<functional> 등 STL 을 넣으므로 yr_debug_param.h 에서 떼어 두었습니다.
// magic_enum 의 범위(기본 -128~128, MAGIC_ENUM_RANGE_MIN·MAX) 밖 값은 이름 표에 없고, 기본값이 표에 없으면 표가 알리고 숫자 입력으로 내립니다.

#include "yr_debug_param.h"

#include "../../externals/magic_enum/magic_enum.hpp"

namespace yr::detail {

    template<class E> struct DebugParamEnumNames {
        static const DebugParamEnumName* table(uint32_t* count) {
            // 범위 안 값이 하나도 없으면 magic_enum 의 다른 함수는 static_assert 로 막히므로 enum_count 로 먼저 거름.
            if constexpr (magic_enum::enum_count<E>() == 0) {
                *count = 0;
                return nullptr;
            }
            else {
                constexpr auto entries = magic_enum::enum_entries<E>();
                static DebugParamEnumName names[entries.size()];
                static bool filled = false;
                if (!filled) {
                    filled = true;
                    for (size_t i = 0; i < entries.size(); ++i) {
                        names[i] = DebugParamEnumName{ entries[i].second.data(), uint32_t(entries[i].second.size()), int64_t(entries[i].first) };
                    }
                }
                *count = uint32_t(entries.size());
                return names;
            }
        }
    };

}

#endif
