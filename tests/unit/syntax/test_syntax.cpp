// 글 색칠(spec-48 ME4: src/ui/yr_ui_syntax.h·.cpp lexSyntaxLine·SYNTAX_GLSL·SYNTAX_JSON·SYNTAX_JI·findSyntax) CPU 단위 시험.
// tests/unit/syntax/build.bat 이 MSVC 로 직접 빌드합니다.
//   표: 셋 모두 낱말이 바이트 오름차순·겹침 없음·ASCII 이름.
//   GLSL: 키워드·꼴·내장, 수(지수·16진 접미·점으로 시작), 글·이스케이프·닫히지 않은 글, 줄 주석, 줄을 넘는 묶음 주석(상태 1, 빈 줄도 이어감),
//         '\\' 로 이어지는 전처리 줄과 그 안의 줄 주석(상태 2), 연산자, 낱말 일부만 맞는 이름, ASCII 밖 글자.
//   JSON: 글·수·true·null·연산자, 주석 없음. JI: @꼬리표·꼴·clone·키워드. findSyntax: 이름 셋, 대문자·빈 글은 없음.
// 종류는 글자 하나로 적어 견줍니다: T TEXT, K KEYWORD, Y TYPE, B BUILTIN, N NUMBER, S STRING, C COMMENT, P PREPROCESSOR, O OPERATOR.

#include "../../../src/ui/yr_ui_syntax.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

using namespace yr;
using namespace yr::ui;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

/// 줄 하나를 읽어 종류 글자열과 견줍니다. 끝 상태가 wantState 여야 합니다.
static bool lex(const SyntaxTable& t, const char32_t* line, uint8_t state, const char* want, uint8_t wantState) {
    size_t n = 0;
    while (line[n]) { ++n; }
    SyntaxKind kinds[256];
    const uint8_t got = lexSyntaxLine(t, line, n, state, kinds);
    char text[257];
    for (size_t i = 0; i < n; ++i) { text[i] = "TKYBNSCPO"[int(kinds[i])]; }
    text[n] = 0;
    const bool ok = std::strcmp(text, want) == 0 && got == wantState;
    if (!ok) { std::printf("  %s: got %s (state %u) want %s (state %u)\n", t.name, text, unsigned(got), want, unsigned(wantState)); }
    return ok;
}

int main() {
    // ---- 표 ----
    for (const SyntaxTable* t : { &SYNTAX_GLSL, &SYNTAX_JSON, &SYNTAX_JI }) {
        bool sorted = t->wordCount > 0;
        for (uint32_t i = 0; i < t->wordCount; ++i) {
            const char* w = t->words[i].word;
            bool ident = w[0] && !(w[0] >= '0' && w[0] <= '9');
            for (const char* p = w; *p; ++p) { ident = ident && (*p == '_' || (*p >= '0' && *p <= '9') || ((*p | 0x20) >= 'a' && (*p | 0x20) <= 'z')); }
            if (!ident || (i > 0 && std::strcmp(t->words[i - 1].word, w) >= 0)) {
                std::printf("  %s: word %u \"%s\"\n", t->name, i, w);
                sorted = false;
            }
            if (t->words[i].kind == SyntaxKind::TEXT) { sorted = false; }
        }
        CHECK(sorted);
    }
    CHECK(findSyntax("glsl") == &SYNTAX_GLSL && findSyntax("json") == &SYNTAX_JSON && findSyntax("ji") == &SYNTAX_JI);
    CHECK(findSyntax("GLSL") == nullptr && findSyntax("") == nullptr && findSyntax("hlsl") == nullptr);

    // ---- GLSL ----
    const SyntaxTable& g = SYNTAX_GLSL;
    CHECK(lex(g, U"uniform vec4 c;", 0, "KKKKKKKTYYYYTTO", 0));
    CHECK(lex(g, U"x = max(1.0e-3, .5) + 0x7Fu;", 0, "TTOTBBBONNNNNNOTNNOTOTNNNNNO", 0));
    CHECK(lex(g, U"s = \"a\\\"b\"; // hi", 0, "TTOTSSSSSSOTCCCCC", 0));
    CHECK(lex(g, U"\"ab", 0, "SSS", 0));                                     // 닫히지 않은 글은 줄 끝까지
    CHECK(lex(g, U"a /* b", 0, "TTCCCC", 1));                                 // 묶음 주석이 줄을 넘음
    CHECK(lex(g, U"", 1, "", 1));                                             // 빈 줄도 이어감
    CHECK(lex(g, U"c */ d", 1, "CCCCTT", 0));
    CHECK(lex(g, U"/**/x", 0, "CCCCT", 0));
    CHECK(lex(g, U"  #define F(x) \\", 0, "PPPPPPPPPPPPPPPP", 2));            // '\\' 로 끝나면 다음 줄로
    CHECK(lex(g, U"  (x) // c", 2, "PPPPPPCCCC", 0));                         // 이어진 줄, 줄 주석은 주석
    CHECK(lex(g, U"#version 460", 0, "PPPPPPPPPPPP", 0));
    CHECK(lex(g, U"a # b", 0, "TTTTT", 0));                                   // 줄 머리가 아닌 '#' 은 전처리가 아님
    CHECK(lex(g, U"in int vec4x int2", 0, "KKTYYYTTTTTTTTTTT", 0));          // 낱말 일부만 맞는 이름은 TEXT
    CHECK(lex(g, U"gl_Position", 0, "BBBBBBBBBBB", 0));
    CHECK(lex(g, U"가 = 1", 0, "TTOTN", 0));                              // ASCII 밖 글자는 TEXT
    CHECK(lex(g, U"a1 = b2.x", 0, "TTTOTTTOT", 0));                           // 이름 안 숫자는 수가 아님

    // ---- JSON ----
    const SyntaxTable& j = SYNTAX_JSON;
    CHECK(lex(j, U"{\"a\": [1.5, true, null]}", 0, "OSSSOTONNNOTKKKKOTKKKKOO", 0));
    CHECK(lex(j, U"// x", 0, "TTTT", 0));                                      // 주석 없음
    CHECK(lex(j, U"\"k\\\"\"", 0, "SSSSS", 0));

    // ---- JI ----
    const SyntaxTable& s = SYNTAX_JI;
    CHECK(lex(s, U"@transient float v = clone(a);", 0, "PPPPPPPPPPTYYYYYTTTOTBBBBBOTOO", 0));
    CHECK(lex(s, U"part Foo { Entity e; }", 0, "KKKKTTTTTOTYYYYYYTTOTO", 0));
    CHECK(lex(s, U"@ x", 0, "TTT", 0));                                       // 꼬리표 글자 뒤에 이름이 없으면 TEXT
    CHECK(lex(s, U"#x", 0, "TT", 0));                                         // JI 에는 전처리 없음

    std::printf("syntax: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
