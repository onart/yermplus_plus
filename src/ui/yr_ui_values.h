#ifndef YR_UI_VALUES_H_
#define YR_UI_VALUES_H_

// UI 속성 값 글자를 읽는 규칙(문서·스타일·아틀라스·루트가 함께 씀). 엔진 안에서만 씁니다.

#include <cstdint>
#include <string_view>

namespace yr::ui {

    class Values {
    public:
        static bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
        /// 공백으로 나눈 낱말을 차례로 꺼냅니다. *pos 부터 보고 다음 자리로 옮깁니다. 없으면 빈 값.
        static std::string_view nextWord(std::string_view s, size_t* pos);
        /// 10진 수 하나(부호, 소수점, e 지수). 앞뒤 공백 없이 낱말 전체가 수여야 합니다. 유한하지 않으면 false.
        static bool parseFloat(std::string_view word, float* out);
        /// 공백으로 나눈 수를 최대 max 개 읽습니다. 수가 아닌 낱말이 있거나 max 개를 넘으면 -1, 아니면 읽은 개수.
        static int parseFloats(std::string_view s, float* out, int max);
        /// #rrggbb 또는 #rrggbbaa(16진). 성분은 0~1 로. 아니면 false.
        static bool parseColor(std::string_view s, float* rgba);
    };
}

#endif // YR_UI_VALUES_H_
