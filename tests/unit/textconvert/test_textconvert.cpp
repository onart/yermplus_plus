// 글 변환(TEXT_CONVERT 노드, yr_text_convert.h — spec-11 M0) CPU 단위 시험. tests/unit/textconvert/build.bat 이 MSVC 로 직접 빌드합니다.
//   하나씩 해독·부호화의 경계(1~4 바이트 끝값, 짧은 꼴, 대리 영역, 0x10FFFF 넘음, 잘린 끝, 이어짐 바이트로 시작)와 다시 맞추기,
//   통짜 변환의 알림 수(부른 번마다 한 번, 글 안의 진짜 U+FFFD 는 잘못이 아님), wide(UTF-16 대리 쌍·짝 없는 대리)·NUL 간직·빈 글,
//   네이티브(Windows = wide), 무작위 코드 포인트 왕복(Windows 의 MultiByteToWideChar·WideCharToMultiByte 를 바른 글의 대조로),
//   무작위 바이트를 글꼴의 UTF-8 풀기(yr_text_layout.cpp 의 고리를 옮겨 적은 판)와 대조.
// 알림(YR_DEBUG_ALERT)은 NDEBUG 없는 빌드에서 창이 없으면 로그만 남기고 계속하므로 debugAlertCount 로 셉니다.

#include "yr_text_convert.h"
#include "yr_log.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static uint32_t alerts() { return debugAlertCount(); }

/// 고정 씨앗 난수(splitmix64).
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

/// 바이트 열 → 하나씩 해독한 코드 포인트 열이 기대와 같은지.
static bool decodesTo(const char* bytes, size_t n, const char32_t* want, size_t wantN) {
    StringView s(bytes, n);
    size_t pos = 0;
    size_t k = 0;
    while (pos < n) {
        const size_t before = pos;
        const char32_t c = decodeUtf8(s, &pos);
        if (pos <= before) { return false; }
        if (k >= wantN || c != want[k]) { return false; }
        ++k;
    }
    return k == wantN;
}
#define DECODES(bytes, ...) do { const char32_t w_[] = { __VA_ARGS__ }; CHECK(decodesTo(bytes, sizeof(bytes) - 1, w_, sizeof(w_) / sizeof(w_[0]))); } while (0)

static void testDecodeEdges() {
    DECODES("A", U'A');
    DECODES("\x7F", 0x7F);
    DECODES("\xC2\x80", 0x80);
    DECODES("\xDF\xBF", 0x7FF);
    DECODES("\xE0\xA0\x80", 0x800);
    DECODES("\xEF\xBF\xBF", 0xFFFF);
    DECODES("\xF0\x90\x80\x80", 0x10000);
    DECODES("\xF4\x8F\xBF\xBF", 0x10FFFF);
    DECODES("\xEA\xB0\x80", 0xAC00);   // 가
    DECODES("\xEF\xBF\xBD", 0xFFFD);   // 진짜 U+FFFD
    // NUL 도 글자 하나.
    {
        const char z[] = { 'a', '\0', 'b' };
        const char32_t w[] = { U'a', 0, U'b' };
        CHECK(decodesTo(z, 3, w, 3));
    }
    // 잘못된 것: 한 바이트만 넘기고 다시 맞춤.
    DECODES("\x80", 0xFFFD);
    DECODES("\xBF" "A", 0xFFFD, U'A');
    DECODES("\xC0\x80", 0xFFFD, 0xFFFD);               // 짧은 꼴(C0·C1 은 늘 잘못)
    DECODES("\xC1\xBF", 0xFFFD, 0xFFFD);
    DECODES("\xE0\x80\x80", 0xFFFD, 0xFFFD, 0xFFFD);   // 짧은 꼴 3 바이트
    DECODES("\xF0\x80\x80\x80", 0xFFFD, 0xFFFD, 0xFFFD, 0xFFFD);
    DECODES("\xED\xA0\x80", 0xFFFD, 0xFFFD, 0xFFFD);   // 대리 영역 D800
    DECODES("\xED\xBF\xBF", 0xFFFD, 0xFFFD, 0xFFFD);   // DFFF
    DECODES("\xED\x9F\xBF", 0xD7FF);                   // 대리 바로 앞은 됨
    DECODES("\xF4\x90\x80\x80", 0xFFFD, 0xFFFD, 0xFFFD, 0xFFFD);   // 0x110000
    DECODES("\xF5\x80\x80\x80", 0xFFFD, 0xFFFD, 0xFFFD, 0xFFFD);
    DECODES("\xFF", 0xFFFD);
    DECODES("\xE2\x82", 0xFFFD, 0xFFFD);               // 잘린 끝
    DECODES("\xE2\x82" "A", 0xFFFD, 0xFFFD, U'A');     // 이어짐이 아닌 바이트에서 끊김
    DECODES("\xF0\x9F\x98", 0xFFFD, 0xFFFD, 0xFFFD);
    // 끝에서는 0 을 돌려주고 자리를 그대로 둠.
    {
        size_t pos = 1;
        CHECK(decodeUtf8(StringView("a", 1), &pos) == 0);
        CHECK(pos == 1);
    }
}

static void testEncodeEdges() {
    char b[4];
    CHECK(encodeUtf8(U'A', b) == 1 && b[0] == 'A');
    CHECK(encodeUtf8(0, b) == 1 && b[0] == 0);
    CHECK(encodeUtf8(0x80, b) == 2 && std::memcmp(b, "\xC2\x80", 2) == 0);
    CHECK(encodeUtf8(0x7FF, b) == 2 && std::memcmp(b, "\xDF\xBF", 2) == 0);
    CHECK(encodeUtf8(0x800, b) == 3 && std::memcmp(b, "\xE0\xA0\x80", 3) == 0);
    CHECK(encodeUtf8(0xFFFF, b) == 3 && std::memcmp(b, "\xEF\xBF\xBF", 3) == 0);
    CHECK(encodeUtf8(0x10000, b) == 4 && std::memcmp(b, "\xF0\x90\x80\x80", 4) == 0);
    CHECK(encodeUtf8(0x10FFFF, b) == 4 && std::memcmp(b, "\xF4\x8F\xBF\xBF", 4) == 0);
    CHECK(encodeUtf8(0xD800, b) == 3 && std::memcmp(b, "\xEF\xBF\xBD", 3) == 0);
    CHECK(encodeUtf8(0xDFFF, b) == 3 && std::memcmp(b, "\xEF\xBF\xBD", 3) == 0);
    CHECK(encodeUtf8(0x110000, b) == 3 && std::memcmp(b, "\xEF\xBF\xBD", 3) == 0);
    CHECK(encodeUtf8(char32_t(0xFFFFFFFFu), b) == 3 && std::memcmp(b, "\xEF\xBF\xBD", 3) == 0);
}

static void testWholeAndAlerts() {
    // 바른 글: 알림 없음, 진짜 U+FFFD 도 알림 없음.
    {
        const uint32_t a0 = alerts();
        const Array<char32_t> cps = utf8ToCodePoints("a\xEA\xB0\x80\xF0\x9F\x98\x80\xEF\xBF\xBD");
        CHECK(cps.size() == 4 && cps[0] == U'a' && cps[1] == 0xAC00 && cps[2] == 0x1F600 && cps[3] == 0xFFFD);
        CHECK(alerts() == a0);
        const String back = codePointsToUtf8(cps.data(), cps.size());
        CHECK(back == StringView("a\xEA\xB0\x80\xF0\x9F\x98\x80\xEF\xBF\xBD"));
        CHECK(alerts() == a0);
    }
    // 잘못된 바이트 여럿이어도 부른 번마다 한 번.
    {
        const uint32_t a0 = alerts();
        const Array<char32_t> cps = utf8ToCodePoints("\x80\x80" "a\xC0");
        CHECK(cps.size() == 4 && cps[0] == 0xFFFD && cps[1] == 0xFFFD && cps[2] == U'a' && cps[3] == 0xFFFD);
        CHECK(alerts() == a0 + 1);
        (void)utf8ToWide("\xFF\xFE");
        CHECK(alerts() == a0 + 2);
    }
    // 코드 포인트 쪽 잘못: 대리·넘음 → U+FFFD + 알림 한 번.
    {
        const uint32_t a0 = alerts();
        const char32_t bad[] = { U'x', 0xD800, 0x110000, U'y' };
        const String s = codePointsToUtf8(bad, 4);
        CHECK(s == StringView("x\xEF\xBF\xBD\xEF\xBF\xBDy"));
        CHECK(alerts() == a0 + 1);
    }
    // 빈 글.
    {
        const uint32_t a0 = alerts();
        CHECK(utf8ToCodePoints("").empty());
        CHECK(codePointsToUtf8(nullptr, 0).empty());
        const WideString w = utf8ToWide("");
        CHECK(w.empty() && w.size() == 0 && w.cStr()[0] == 0);
        CHECK(wideToUtf8(nullptr, 0).empty());
        CHECK(alerts() == a0);
    }
}

static void testWide() {
    static_assert(sizeof(wchar_t) == 2, "이 시험은 Windows(UTF-16 wchar_t)에서 돕니다");
    // 가 😀 → AC00, D83D DE00, 늘 널 끝.
    {
        const WideString w = utf8ToWide("\xEA\xB0\x80\xF0\x9F\x98\x80");
        CHECK(w.size() == 3);
        CHECK(w[0] == 0xAC00 && w[1] == 0xD83D && w[2] == 0xDE00 && w.cStr()[3] == 0);
        CHECK(wideToUtf8(w.data(), w.size()) == StringView("\xEA\xB0\x80\xF0\x9F\x98\x80"));
        // begin·end
        size_t n = 0;
        for (wchar_t c : w) { (void)c; ++n; }
        CHECK(n == 3);
    }
    // NUL 간직.
    {
        const char z[] = { 'a', '\0', 'b' };
        const WideString w = utf8ToWide(StringView(z, 3));
        CHECK(w.size() == 3 && w[1] == 0 && w[2] == L'b' && w.cStr()[3] == 0);
        const String back = wideToUtf8(w.data(), w.size());
        CHECK(back.size() == 3 && back[1] == 0 && back[2] == 'b');
    }
    // 짝 없는 대리: 높은 것만·낮은 것만·뒤집힌 짝 — 한 단위씩 U+FFFD, 알림 한 번.
    {
        const uint32_t a0 = alerts();
        const wchar_t lone[] = { L'a', wchar_t(0xD83D), L'b', wchar_t(0xDE00), wchar_t(0xDE00), wchar_t(0xD83D) };
        const String s = wideToUtf8(lone, 6);
        CHECK(s == StringView("a\xEF\xBF\xBD" "b\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD"));
        CHECK(alerts() == a0 + 1);
        // 끝에 걸린 높은 대리.
        const wchar_t tail[] = { L'a', wchar_t(0xD800) };
        CHECK(wideToUtf8(tail, 2) == StringView("a\xEF\xBF\xBD"));
        CHECK(alerts() == a0 + 2);
    }
    // clone·이동.
    {
        WideString a = utf8ToWide("xyz");
        WideString b = a.clone();
        CHECK(b.size() == 3 && b.data() != a.data() && b[2] == L'z');
        WideString c = static_cast<WideString&&>(a);
        CHECK(c.size() == 3 && a.empty() && a.cStr()[0] == 0);
        a = static_cast<WideString&&>(c);
        CHECK(a.size() == 3 && c.empty());
    }
    // 네이티브 = wide(Windows).
    {
        const NativeString n = utf8ToNative("\xEA\xB0\x80/a");
        CHECK(n.size() == 3 && n[0] == 0xAC00 && n[1] == L'/');
        CHECK(nativeToUtf8(n.data(), n.size()) == StringView("\xEA\xB0\x80/a"));
    }
}

/// 무작위 코드 포인트(대리 빼고, 구간마다 고루).
static char32_t randomCodePoint(Rng& r) {
    for (;;) {
        uint32_t v;
        switch (r.below(5)) {
        case 0: v = r.below(0x80); break;
        case 1: v = 0x80 + r.below(0x800 - 0x80); break;
        case 2: v = 0x800 + r.below(0x10000 - 0x800); break;
        case 3: v = 0x10000 + r.below(0x110000 - 0x10000); break;
        default: v = 0xAC00 + r.below(11172); break;
        }
        if (v >= 0xD800 && v <= 0xDFFF) { continue; }
        return char32_t(v);
    }
}

static void testRandomRoundTrip() {
    Rng r(0x5EEDu);
    const uint32_t a0 = alerts();
    char ref[256];
    wchar_t wref[128];
    for (int iter = 0; iter < 20000; ++iter) {
        char32_t cps[24];
        const size_t n = r.below(24);
        for (size_t i = 0; i < n; ++i) { cps[i] = randomCodePoint(r); }
        const String u8 = codePointsToUtf8(cps, n);
        const Array<char32_t> back = utf8ToCodePoints(u8);
        bool same = back.size() == n;
        for (size_t i = 0; same && i < n; ++i) { same = back[i] == cps[i]; }
        CHECK(same);
        const WideString w = utf8ToWide(u8);
        CHECK(wideToUtf8(w.data(), w.size()) == u8.view());
        // Windows 대조(바른 글만): 같은 UTF-16·같은 UTF-8.
        const int wn = u8.empty() ? 0 : MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, u8.data(), int(u8.size()), wref, 128);
        CHECK(size_t(wn) == w.size());
        CHECK(wn == 0 || std::memcmp(wref, w.data(), size_t(wn) * sizeof(wchar_t)) == 0);
        const int bn = w.empty() ? 0 : WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), int(w.size()), ref, 256, nullptr, nullptr);
        CHECK(size_t(bn) == u8.size());
        CHECK(bn == 0 || std::memcmp(ref, u8.data(), size_t(bn)) == 0);
        if (g_failed) { return; }
    }
    CHECK(alerts() == a0);
}

/// 글꼴의 UTF-8 풀기 — src/font/yr_text_layout.cpp TextLayout::layout 의 「1. 코드 포인트마다」 고리(131~156 줄, 2026-11-21 main a1e6f80)를
/// 글자 그대로 옮겨 적은 판입니다. 그 고리가 바뀌면 이 판도 따라 바꿉니다(갈아 끼우면 이 대조는 진짜 호출로).
static void fontDecode(const char* text, size_t size, Array<uint32_t>* cpsOut, Array<uint32_t>* endsOut) {
    const unsigned char* s = reinterpret_cast<const unsigned char*>(text);
    size_t at = 0;
    while (at < size) {
        uint32_t cp;
        // UTF-8 하나. 잘못된 열(넘친 길이·짧은 꼴·대리 쌍·0x10FFFF 넘음·잘린 끝)은 U+FFFD 로 보고 한 바이트만 넘깁니다.
        cp = 0xFFFDu;
        const unsigned char b0 = s[at];
        uint32_t n = 1;
        if(b0 < 0x80u) { cp = b0; }
        else if(b0 >= 0xC2u && b0 <= 0xF4u) {
            const uint32_t len = b0 < 0xE0u ? 2u : b0 < 0xF0u ? 3u : 4u;
            if(at + len <= size) {
                uint32_t v = b0 & (0x7Fu >> len);
                bool ok = true;
                for(uint32_t k = 1; k < len; ++k) {
                    if((s[at + k] & 0xC0u) != 0x80u) { ok = false; break; }
                    v = (v << 6) | (s[at + k] & 0x3Fu);
                }
                const uint32_t minimum = len == 2 ? 0x80u : len == 3 ? 0x800u : 0x10000u;
                if(ok && v >= minimum && v <= 0x10FFFFu && (v < 0xD800u || v > 0xDFFFu)) {
                    cp = v;
                    n = len;
                }
            }
        }
        at += n;
        cpsOut->pushBack(cp);
        endsOut->pushBack(uint32_t(at));
    }
}

static void testAgainstFont() {
    Rng r(0xF0E7u);
    char buf[40];
    for (int iter = 0; iter < 100000; ++iter) {
        const size_t n = r.below(40);
        for (size_t i = 0; i < n; ++i) {
            // 이어짐·앞 바이트 쪽을 자주.
            const uint32_t k = r.below(4);
            buf[i] = char(k == 0 ? r.below(0x80) : k == 1 ? 0x80 + r.below(0x40) : k == 2 ? 0xC0 + r.below(0x40) : r.below(256));
        }
        Array<uint32_t> fcps, fends;
        fontDecode(buf, n, &fcps, &fends);
        const StringView s(buf, n);
        size_t pos = 0;
        size_t k = 0;
        bool same = true;
        while (pos < n && same) {
            const char32_t c = decodeUtf8(s, &pos);
            same = k < fcps.size() && uint32_t(c) == fcps[k] && pos == fends[k];
            ++k;
        }
        CHECK(same && k == fcps.size());
        const Array<char32_t> whole = utf8ToCodePoints(s);
        bool sameWhole = whole.size() == fcps.size();
        for (size_t i = 0; sameWhole && i < whole.size(); ++i) { sameWhole = uint32_t(whole[i]) == fcps[i]; }
        CHECK(sameWhole);
        if (g_failed) { return; }
    }
}

int main() {
    testDecodeEdges();
    testEncodeEdges();
    testWholeAndAlerts();
    testWide();
    testRandomRoundTrip();
    testAgainstFont();
    std::printf("textconvert: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
