#ifndef YR_STRING_TABLE_H_
#define YR_STRING_TABLE_H_

// 지역화 문자열 표(spec-10 H4b, UI 축 9). 언어마다 애셋 하나(키 → 문자열)이고, 굽지 않는 UTF-8 텍스트를 런타임이 바로 읽습니다.
//
//   # 주석(줄의 첫 공백 아닌 글자가 #)
//   menu.start = 시작
//   menu.quit  = 끝내기
//   msg.score  = 점수: {0}점\n최고: {1}점
//
// 형식:
//   - 줄마다 `키 = 값`. 빈 줄·주석 줄은 건너뜁니다. 줄 끝 '\r' 은 버리고, 파일 앞의 UTF-8 BOM 도 버립니다.
//   - 키: [A-Za-z0-9_.-] 한 글자 이상, 앞뒤 공백은 버림. 같은 키가 두 번이면 DUPLICATE_KEY.
//   - 값: '=' 뒤에서 앞뒤 공백·탭을 버린 나머지(빈 값도 됨). 이스케이프 \n(줄바꿈) \t(탭) \\(역슬래시) \s(공백 — 값 앞뒤 공백을 남길 때).
//     그 밖의 '\' 다음 글자는 SYNTAX 입니다. 값은 올바른 UTF-8 이어야 합니다.
//   - 실패하면 errorLine 에 1 부터 센 줄 번호를 줍니다.
//
// 언어 바꾸기: 윗단이 언어마다 StringTable 과 글꼴 목록(TextLayoutOptions::fonts — 한·중·일 한자는 지역마다 자형이 달라 목록도 바뀜)을
// 함께 들고 바꿉니다. 마크업 글자 중 키로 가리킨 것("@키")만 resolve 로 다시 풀어 다시 잽니다(무엇을 다시 잴지는 윗단 몫).
// 자리 채우기({0})는 코드가 값을 넣습니다(format).
//
// 만든 뒤에는 읽기만 하므로 여러 스레드가 함께 써도 됩니다. 옮길 수만 있습니다.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include "../core/yr_array.h"

namespace yr {

    class StringTable {
    public:
        enum class Result {
            OK,
            /// data 가 nullptr 인데 size > 0, 또는 4GB 이상.
            INVALID_ARGUMENT,
            /// '=' 없는 줄, 키가 비었거나 허용 밖 글자, 모르는 이스케이프, 값이 올바른 UTF-8 이 아님.
            SYNTAX,
            /// 같은 키가 또 나옴.
            DUPLICATE_KEY,
        };

        StringTable() = default;
        ~StringTable() = default;
        StringTable(StringTable&&) noexcept = default;
        StringTable& operator=(StringTable&&) noexcept = default;
        StringTable(const StringTable&) = delete;
        StringTable& operator=(const StringTable&) = delete;

        /// 읽고 검사해 복사합니다(만든 뒤 data 를 놓아도 됩니다). 실패하면 out 은 건드리지 않습니다. errorLine 은 nullptr 이어도 됩니다.
        static Result create(const void* data, size_t size, StringTable* out, uint32_t* errorLine);

        bool isCreated() const noexcept { return created_; }
        uint32_t count() const noexcept { return static_cast<uint32_t>(entries_.size()); }

        /// 키의 문자열. 없으면 false(text 는 건드리지 않음). 문자열은 이 표가 살아 있는 동안 유효합니다.
        bool find(std::string_view key, std::string_view* text) const;

        /// 마크업 글자를 풉니다. "@키" → 표의 문자열(키가 없으면 로그를 남기고 원문 그대로 — 화면에 키가 보이게),
        /// "@@…" → "@…"(앞의 @ 하나를 뗌), 그 밖은 그대로. 돌려준 것은 원문이나 이 표를 가리킵니다.
        std::string_view resolve(std::string_view text) const;

        /// 자리 채우기: pattern 의 {n}(10 진수) 을 args[n] 으로, "{{" → "{", "}}" → "}". 번호가 args 밖이거나 닫히지 않은 '{' 는
        /// 그대로 둡니다(화면에 보이게). out 을 비우고 씁니다.
        static void format(std::string_view pattern, const std::string_view* args, uint32_t argCount, std::string* out);

    private:
        struct Entry {
            uint32_t keyOffset, keyLength;
            uint32_t valueOffset, valueLength;
        };
        /// 키·값을 이어 둔 덩어리. entries_ 는 키 오름차순.
        std::string blob_;
        Array<Entry> entries_;
        bool created_ = false;
    };
}

#endif
