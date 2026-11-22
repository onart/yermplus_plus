// IME 버퍼 거울(TEXT_INPUT 노드, yr_text_mirror.h — spec-08a P6 R4·R2) CPU 단위 시험. tests/unit/textmirror/build.bat 이 MSVC 로 직접
// 빌드합니다.
//   입력칸 글로 채운 버퍼에서: 끝에서 치기, 이미 있던 글 지우기(R2), 가운데 캐럿(`aa` — 캐럿에 붙여 읽음), 캐럿 뒤 지우기(DEL),
//   가운데 넣기, 선택 갈음·선택 지우기(순서 거꾸로 준 선택), 조합 중(구역 밖만 확정 글, 캐럿 = 조합 자리)·조합 확정·도깨비불 묶음,
//   서로게이트(지우기 하나·쌍 가운데서 끊긴 앞·뒤 공통), 캐럿에서 떨어진 바뀜(false·아무것도 안 냄·본 것으로 둠), 선택만 옮김,
//   음수 선택(글 끝), reset() 뒤 빈 버퍼. 무작위 묶음: 가짜 입력칸에 낸 키·문자를 그대로 넣으면 IME 의 확정 글·캐럿과 같아지는지
//   (선택을 같은 글로 갈음해 글이 그대로인 때는 캐럿을 보지 않음 — 선택만 옮긴 것과 구별할 수 없음).

#include "../../../src/platform/yr_text_mirror.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

using namespace yr;
using yr::detail::TextMirror;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed) {}
    uint64_t next() {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    uint32_t below(uint32_t n) { return n ? uint32_t(next() % n) : 0; }
};

/// UTF-16 글(0 끝)의 단위 수.
static int32_t len16(const char16_t* s) {
    int32_t n = 0;
    while (s[n]) { ++n; }
    return n;
}

/// update 한 번의 결과.
struct Out {
    bool ok = false;
    uint32_t erase = 0, forward = 0;
    Array<char32_t> text;
};

static Out feed(TextMirror& m, const char16_t* s, int32_t cs, int32_t ce, int32_t sa, int32_t sb) {
    Out o;
    o.ok = m.update(s, len16(s), cs, ce, sa, sb, &o.erase, &o.forward, &o.text);
    return o;
}

static bool textIs(const Array<char32_t>& t, const char32_t* want) {
    size_t n = 0;
    while (want[n]) { ++n; }
    if (t.size() != n) { return false; }
    for (size_t i = 0; i < n; ++i) {
        if (t[i] != want[i]) { return false; }
    }
    return true;
}

static bool sentIs(const TextMirror& m, const char16_t* want) {
    const int32_t n = len16(want);
    if (int32_t(m.sent().size()) != n) { return false; }
    for (int32_t i = 0; i < n; ++i) {
        if (m.sent()[size_t(i)] != want[i]) { return false; }
    }
    return true;
}

/// 가짜 입력칸(TextField 의 지우기·넣기 꼴: 선택이 있으면 지우기 하나가 선택을, 문자는 선택을 갈음).
struct Field {
    Array<char32_t> chars;
    uint32_t caret = 0, anchor = 0;
    void eraseRange(uint32_t lo, uint32_t hi) {
        Array<char32_t> next;
        for (uint32_t i = 0; i < chars.size(); ++i) {
            if (i < lo || i >= hi) { next.pushBack(chars[i]); }
        }
        chars.swap(next);
        caret = anchor = lo;
    }
    void key(bool forward) {
        uint32_t lo = caret < anchor ? caret : anchor, hi = caret < anchor ? anchor : caret;
        if (lo == hi) {
            if (!forward && lo > 0) { --lo; }
            else if (forward && hi < chars.size()) { ++hi; }
        }
        eraseRange(lo, hi);
    }
    void put(char32_t c) {
        const uint32_t lo = caret < anchor ? caret : anchor, hi = caret < anchor ? anchor : caret;
        if (lo != hi) { eraseRange(lo, hi); }
        Array<char32_t> next;
        for (uint32_t i = 0; i < caret; ++i) { next.pushBack(chars[i]); }
        next.pushBack(c);
        for (uint32_t i = caret; i < chars.size(); ++i) { next.pushBack(chars[i]); }
        chars.swap(next);
        caret = anchor = caret + 1;
    }
    void apply(const Out& o) {
        for (uint32_t i = 0; i < o.erase; ++i) { key(false); }
        for (uint32_t i = 0; i < o.forward; ++i) { key(true); }
        for (char32_t c : o.text) { put(c); }
    }
};

static void toUnits(const Array<char32_t>& cp, Array<char16_t>* out) {
    out->clear();
    for (char32_t c : cp) {
        if (c >= 0x10000) {
            out->pushBack(char16_t(0xD800 + ((c - 0x10000) >> 10)));
            out->pushBack(char16_t(0xDC00 + ((c - 0x10000) & 0x3FF)));
        }
        else { out->pushBack(char16_t(c)); }
    }
}

/// 코드 포인트 번호 → 단위 번호.
static int32_t unitAt(const Array<char32_t>& cp, uint32_t i) {
    int32_t u = 0;
    for (uint32_t k = 0; k < i; ++k) { u += cp[k] >= 0x10000 ? 2 : 1; }
    return u;
}

static void testBasic() {
    // R2: 입력칸 "0.5" 로 채운 버퍼, 끝 캐럿에서 지우기 → BACKSPACE 하나
    {
        TextMirror m;
        m.reset(u"0.5", 3, 3, 3);
        Out o = feed(m, u"0.", -1, -1, 2, 2);
        CHECK(o.ok && o.erase == 1 && o.forward == 0 && o.text.empty());
        CHECK(sentIs(m, u"0.") && m.selectionStart() == 2 && m.selectionEnd() == 2);
        o = feed(m, u"0.7", -1, -1, 3, 3);   // 끝에서 치기
        CHECK(o.ok && o.erase == 0 && o.forward == 0 && textIs(o.text, U"7"));
        o = feed(m, u"", -1, -1, 0, 0);      // 다 지움(한 번에 셋)
        CHECK(o.ok && o.erase == 3 && o.text.empty());
    }
    // 가운데 캐럿 `aa|`… 캐럿 1 에서 지우기 → 앞의 a(뒤 공통은 캐럿 뒤로 한정)
    {
        TextMirror m;
        m.reset(u"aa", 2, 1, 1);
        Out o = feed(m, u"a", -1, -1, 0, 0);
        CHECK(o.ok && o.erase == 1 && o.forward == 0 && o.text.empty());
    }
    // 캐럿 뒤 지우기 → DEL
    {
        TextMirror m;
        m.reset(u"abc", 3, 1, 1);
        Out o = feed(m, u"ac", -1, -1, 1, 1);
        CHECK(o.ok && o.erase == 0 && o.forward == 1 && o.text.empty());
    }
    // 가운데 넣기
    {
        TextMirror m;
        m.reset(u"ac", 2, 1, 1);
        Out o = feed(m, u"abc", -1, -1, 2, 2);
        CHECK(o.ok && o.erase == 0 && o.forward == 0 && textIs(o.text, U"b"));
    }
    // 선택 갈음(문자만)·선택 지우기(BACKSPACE 하나)·거꾸로 준 선택
    {
        TextMirror m;
        m.reset(u"abcd", 4, 3, 1);
        CHECK(m.selectionStart() == 1 && m.selectionEnd() == 3);
        Out o = feed(m, u"aXd", -1, -1, 2, 2);
        CHECK(o.ok && o.erase == 0 && o.forward == 0 && textIs(o.text, U"X"));
        m.reset(u"abcd", 4, 1, 3);
        o = feed(m, u"ad", -1, -1, 1, 1);
        CHECK(o.ok && o.erase == 1 && o.forward == 0 && o.text.empty());
        m.reset(u"abcd", 4, 1, 3);           // 선택 밖까지 지움 → 키로 못 나타냄
        o = feed(m, u"d", -1, -1, 0, 0);
        CHECK(!o.ok && o.erase == 0 && o.forward == 0 && o.text.empty());
    }
    // 선택만 옮김·음수 선택(글 끝)
    {
        TextMirror m;
        m.reset(u"abc", 3, -1, -1);
        CHECK(m.selectionStart() == 3 && m.selectionEnd() == 3);
        Out o = feed(m, u"abc", -1, -1, 1, 2);
        CHECK(o.ok && o.erase == 0 && o.forward == 0 && o.text.empty());
        CHECK(m.selectionStart() == 1 && m.selectionEnd() == 2);
        o = feed(m, u"abc", -1, -1, -1, 99);
        CHECK(o.ok && m.selectionStart() == 3 && m.selectionEnd() == 3);
        m.reset(u"abc", 3, 99, 1);           // 범위 밖 선택은 글 끝
        CHECK(m.selectionStart() == 1 && m.selectionEnd() == 3);
    }
    // 뒤 공통은 앞서 본 캐럿 뒤로만: `ab|` 에서 앞 a 가 빠지고 캐럿이 0 으로 → 캐럿까지 지웠다 다시 씀
    {
        TextMirror m;
        m.reset(u"ab", 2, 2, 2);
        Out o = feed(m, u"b", -1, -1, 0, 0);
        CHECK(o.ok && o.erase == 2 && o.forward == 0 && textIs(o.text, U"b"));
    }
    // 캐럿 앞에서 끝나는 앞쪽 바뀜 → 캐럿까지 지웠다 다시 씀
    {
        TextMirror m;
        m.reset(u"abc", 3, 3, 3);
        Out o = feed(m, u"xbc", -1, -1, 3, 3);
        CHECK(o.ok && o.erase == 3 && o.forward == 0 && textIs(o.text, U"xbc"));
    }
    // 캐럿을 사이에 둔 바뀜(앞·뒤 함께 지움) → false, 아무것도 안 냄, 본 것으로 둠
    {
        TextMirror m;
        m.reset(u"abc", 3, 1, 1);
        Out o = feed(m, u"c", -1, -1, 0, 0);
        CHECK(!o.ok && o.erase == 0 && o.forward == 0 && o.text.empty());
        CHECK(sentIs(m, u"c") && m.selectionStart() == 0);
        o = feed(m, u"c", -1, -1, 1, 1);   // 캐럿만 끝으로
        CHECK(o.ok && o.erase == 0 && o.forward == 0 && o.text.empty());
        o = feed(m, u"cd", -1, -1, 2, 2);
        CHECK(o.ok && o.erase == 0 && textIs(o.text, U"d"));
    }
    // reset() 뒤 빈 버퍼에서 치기
    {
        TextMirror m;
        m.reset(u"zz", 2, 2, 2);
        m.reset();
        CHECK(m.sent().empty() && m.selectionStart() == 0 && m.selectionEnd() == 0);
        Out o = feed(m, u"q", -1, -1, 1, 1);
        CHECK(o.ok && o.erase == 0 && textIs(o.text, U"q"));
    }
}

static void testComposition() {
    // 조합 중: 구역 밖만 확정 글, 캐럿 = 조합 자리
    TextMirror m;
    m.reset(u"ab", 2, 2, 2);
    Out o = feed(m, u"abㅎ", 2, 3, 3, 3);   // ㅎ 조합
    CHECK(o.ok && o.erase == 0 && o.forward == 0 && o.text.empty());
    CHECK(sentIs(m, u"ab") && m.selectionStart() == 2 && m.selectionEnd() == 2);
    o = feed(m, u"ab한", 2, 3, 3, 3);        // 한
    CHECK(o.ok && o.text.empty());
    o = feed(m, u"ab한", -1, -1, 3, 3);      // 확정
    CHECK(o.ok && o.erase == 0 && textIs(o.text, U"한"));
    // 가운데 조합: 캐럿 = 조합 자리(IME 선택이 아님)
    m.reset(u"ab", 2, 1, 1);
    o = feed(m, u"aㅎb", 1, 2, 2, 2);
    CHECK(o.ok && o.text.empty() && m.selectionStart() == 1 && m.selectionEnd() == 1);
    o = feed(m, u"a한b", -1, -1, 2, 2);
    CHECK(o.ok && o.erase == 0 && o.forward == 0 && textIs(o.text, U"한"));
    // 도깨비불 묶음: 다 확정 + 하 조합
    m.reset(u"", 0, 0, 0);
    o = feed(m, u"다하", 1, 2, 2, 2);
    CHECK(o.ok && textIs(o.text, U"다") && m.selectionStart() == 1);
    // 범위가 맞지 않는 조합 구역은 없는 것으로
    m.reset(u"", 0, 0, 0);
    o = feed(m, u"xy", 1, 9, 2, 2);
    CHECK(o.ok && textIs(o.text, U"xy"));
    // 조합 중 캐럿 앞 지우기(조합 밖 글이 줄어듦)
    m.reset(u"ab", 2, 2, 2);
    o = feed(m, u"aㅎ", 1, 2, 2, 2);
    CHECK(o.ok && o.erase == 1 && o.text.empty());
}

static void testSurrogate() {
    // 이모지 하나를 지움 → 지우기 하나
    {
        TextMirror m;
        m.reset(u"a\U0001F600", 3, 3, 3);
        Out o = feed(m, u"a", -1, -1, 1, 1);
        CHECK(o.ok && o.erase == 1 && o.text.empty());
        o = feed(m, u"a\U0001F603", -1, -1, 3, 3);   // 쌍 하나를 침 → 문자 하나
        CHECK(o.ok && textIs(o.text, U"\U0001F603"));
    }
    // 앞 공통이 쌍 가운데서 끝남(높은 단위만 같음) → 쌍 앞으로
    {
        TextMirror m;
        m.reset(u"\U0001F600b", 3, 3, 3);
        Out o = feed(m, u"\U0001F603b", -1, -1, 3, 3);
        CHECK(o.ok && o.erase == 2 && textIs(o.text, U"\U0001F603b"));
        Field f;
        f.chars.pushBack(U'\U0001F600');
        f.chars.pushBack(U'b');
        f.caret = f.anchor = 2;
        f.apply(o);
        CHECK(f.chars.size() == 2 && f.chars[0] == U'\U0001F603' && f.chars[1] == U'b');
    }
    // 뒤 공통이 쌍 가운데서 시작(낮은 단위만 같음) → 쌍 뒤로
    {
        TextMirror m;
        m.reset(u"\U0001F600", 2, 0, 0);
        Out o = feed(m, u"\U0001FA00", -1, -1, 0, 0);   // D83E DE00 — 낮은 단위가 같음
        CHECK(o.ok && o.erase == 0 && o.forward == 1 && textIs(o.text, U"\U0001FA00"));
    }
}

/// 무작위: 입력칸 글·캐럿·선택에서 IME 가 캐럿 자리를 고친 꼴(지우기·뒤 지우기·치기·선택 갈음) → 낸 것을 입력칸에 넣으면 IME 글과 같음.
static void testRandom() {
    static const char32_t alphabet[] = { U'a', U'b', U'0', U'.', U'한', U'\U0001F600' };
    Rng rng(0x7E47u);
    int agree = 0;
    for (int round = 0; round < 4000; ++round) {
        Field f;
        const uint32_t n = rng.below(7);
        for (uint32_t i = 0; i < n; ++i) { f.chars.pushBack(alphabet[rng.below(6)]); }
        f.caret = rng.below(n + 1);
        f.anchor = rng.below(3) == 0 ? rng.below(n + 1) : f.caret;
        Array<char16_t> before;
        toUnits(f.chars, &before);
        TextMirror m;
        m.reset(before.data(), int32_t(before.size()), unitAt(f.chars, f.anchor), unitAt(f.chars, f.caret));
        // IME 쪽 고침
        Field ime;
        ime.chars.assign(f.chars.data(), f.chars.size());
        ime.caret = f.caret;
        ime.anchor = f.anchor;
        const uint32_t op = rng.below(4);
        if (op == 0) { ime.key(false); }
        else if (op == 1) { ime.key(true); }
        else {
            const uint32_t k = 1 + rng.below(2);
            for (uint32_t i = 0; i < k; ++i) { ime.put(alphabet[rng.below(6)]); }
        }
        Array<char16_t> after;
        toUnits(ime.chars, &after);
        Out o;
        o.ok = m.update(after.data(), int32_t(after.size()), -1, -1, unitAt(ime.chars, ime.caret), unitAt(ime.chars, ime.caret),
            &o.erase, &o.forward, &o.text);
        CHECK(o.ok);
        f.apply(o);
        bool same = f.chars.size() == ime.chars.size();
        for (uint32_t i = 0; same && i < f.chars.size(); ++i) { same = f.chars[i] == ime.chars[i]; }
        CHECK(same);
        // 선택을 같은 글로 갈음하면 글이 그대로라 선택만 옮긴 것과 구별할 수 없음(입력칸 선택이 남음 — 다음 setTextContext 가 IME 를 맞춤)
        bool unchanged = before.size() == after.size();
        for (size_t i = 0; unchanged && i < before.size(); ++i) { unchanged = before[i] == after[i]; }
        CHECK(unchanged || f.caret == ime.caret);
        if (same) { ++agree; }
    }
    CHECK(agree == 4000);
}

int main() {
    testBasic();
    testComposition();
    testSurrogate();
    testRandom();
    std::printf("textmirror: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
