#ifndef YRSC_ABSL_CHARCONV_SHIM_H_
#define YRSC_ABSL_CHARCONV_SHIM_H_

// Tint(src/tint/utils/strconv/parse_num.cc)가 쓰는 absl::from_chars 의 대체.
// abseil 을 통째로 들이지 않으려고 표준 std::from_chars 로 넘깁니다(MSVC 19.24+, GCC 11+, Clang 17+ 가 부동소수 판을 가짐).

#include <charconv>

namespace absl {
    template<class T>
    inline std::from_chars_result from_chars(const char* first, const char* last, T& value) {
        return std::from_chars(first, last, value);
    }
}

#endif
