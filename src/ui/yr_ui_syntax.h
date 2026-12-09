#ifndef YR_UI_SYNTAX_H_
#define YR_UI_SYNTAX_H_

// 글 색칠(spec-48 ME4): 공통 렉서 하나 + 언어마다 C++ 표(SyntaxTable). 여러 줄 편집기(ui::TextArea)가 씁니다.
//
//   표는 데이터입니다: 낱말 목록(종류별), 줄 주석·묶음 주석 표시, 따옴표, 전처리·꼬리표 글자, 연산자 글자. 렉서는 한 줄씩 읽고 줄 끝 상태
//   (묶음 주석 안·전처리 줄 이어짐)를 돌려주므로, 편집기는 줄마다 끝 상태만 두고 고친 줄부터 끝 상태가 같아질 때까지만 다시 읽습니다.
//   내장 표: SYNTAX_GLSL("glsl"), SYNTAX_JSON("json"), SYNTAX_JI("ji" — 스크립트 부품 spec-37 의 .yrs). 마크업 syntax="glsl" 은 findSyntax 로.
//   낱말은 ASCII 이름([A-Za-z_][A-Za-z0-9_]*)만 찾습니다. ASCII 밖 글자는 TEXT 입니다.

#include <cstddef>
#include <cstdint>
#include "../core/yr_string.h"

namespace yr::ui {

    /// 글자 하나의 색칠 종류. 색은 TextArea 의 syntax-<종류> 속성(TEXT 는 text-color).
    enum class SyntaxKind : uint8_t { TEXT, KEYWORD, TYPE, BUILTIN, NUMBER, STRING, COMMENT, PREPROCESSOR, OPERATOR };
    constexpr uint32_t SYNTAX_KIND_COUNT = 9;

    /// 낱말 하나와 그 종류.
    struct SyntaxWord {
        const char* word;
        SyntaxKind kind;
    };

    /// 언어 하나의 색칠 표. 모든 글은 ASCII 이고, nullptr·0 은 '없음'입니다.
    struct SyntaxTable {
        /// findSyntax 가 찾는 이름("glsl" 꼴, 소문자).
        const char* name;
        /// 낱말 목록. word 의 바이트 오름차순(이분 찾기), 겹침 없음.
        const SyntaxWord* words;
        uint32_t wordCount;
        /// 줄 주석 시작("//").
        const char* lineComment;
        /// 묶음 주석 시작·끝("/*", "*/"). 줄을 넘을 수 있습니다.
        const char* blockOpen;
        const char* blockClose;
        /// 한 줄 글(STRING)을 여닫는 글자들("\"" 꼴). 같은 글자로 닫고, 닫지 않으면 줄 끝까지.
        const char* quotes;
        /// 글 안에서 다음 글자를 그대로 두는 글자('\\').
        char escape;
        /// 줄의 첫 공백 아닌 글자가 이것이면 그 줄은 PREPROCESSOR(주석은 그대로 주석). 줄이 '\\' 로 끝나면 다음 줄로 이어짐.
        char preprocessor;
        /// 이 글자 바로 뒤에 이름이 오면 글자와 이름을 PREPROCESSOR 로(JI 의 @transient 꼴).
        char tag;
        /// OPERATOR 로 칠할 글자들.
        const char* operators;
    };

    extern const SyntaxTable SYNTAX_GLSL;
    extern const SyntaxTable SYNTAX_JSON;
    extern const SyntaxTable SYNTAX_JI;

    /// 내장 표를 이름으로("glsl"·"json"·"ji"). 없으면 nullptr.
    const SyntaxTable* findSyntax(StringView name);

    /// 줄 끝 상태: 0 보통, 1 묶음 주석 안, 2 전처리 줄 이어짐. 첫 줄은 0 에서 시작합니다.
    /// 줄 하나(줄바꿈 없음)를 읽어 글자마다 종류를 kinds[0..count) 에 쓰고, 이 줄 끝 상태를 돌려줍니다. state 는 앞 줄의 끝 상태.
    uint8_t lexSyntaxLine(const SyntaxTable& table, const char32_t* chars, size_t count, uint8_t state, SyntaxKind* kinds);
}

#endif // YR_UI_SYNTAX_H_
