#include "yr_text_convert.h"

#include "yr_log.h"

namespace yr {

    WideString::WideString(const wchar_t* p, size_t n) {
        if (n == 0) { return; }
        units_.reserve(n + 1);
        for (size_t i = 0; i < n; ++i) { units_.pushBack(p[i]); }
        units_.pushBack(L'\0');
    }

    char32_t decodeUtf8(StringView s, size_t* pos) noexcept {
        const size_t at = *pos;
        const size_t size = s.size();
        if (at >= size) { return 0; }
        const unsigned char* b = reinterpret_cast<const unsigned char*>(s.data());
        const unsigned char b0 = b[at];
        if (b0 < 0x80u) {
            *pos = at + 1;
            return char32_t(b0);
        }
        // 잘못된 열은 U+FFFD 로 보고 한 바이트만 넘깁니다(글꼴 yr_text_layout.cpp 와 같은 규칙).
        *pos = at + 1;
        if (b0 < 0xC2u || b0 > 0xF4u) { return REPLACEMENT_CHARACTER; }
        const size_t len = b0 < 0xE0u ? 2u : b0 < 0xF0u ? 3u : 4u;
        if (at + len > size) { return REPLACEMENT_CHARACTER; }
        uint32_t v = b0 & (0x7Fu >> len);
        for (size_t k = 1; k < len; ++k) {
            if ((b[at + k] & 0xC0u) != 0x80u) { return REPLACEMENT_CHARACTER; }
            v = (v << 6) | (b[at + k] & 0x3Fu);
        }
        const uint32_t minimum = len == 2 ? 0x80u : len == 3 ? 0x800u : 0x10000u;
        if (v < minimum || v > 0x10FFFFu || (v >= 0xD800u && v <= 0xDFFFu)) { return REPLACEMENT_CHARACTER; }
        *pos = at + len;
        return char32_t(v);
    }

    size_t encodeUtf8(char32_t c, char* out) noexcept {
        uint32_t v = uint32_t(c);
        if (v > 0x10FFFFu || (v >= 0xD800u && v <= 0xDFFFu)) { v = uint32_t(REPLACEMENT_CHARACTER); }
        if (v < 0x80u) {
            out[0] = char(v);
            return 1;
        }
        if (v < 0x800u) {
            out[0] = char(0xC0u | (v >> 6));
            out[1] = char(0x80u | (v & 0x3Fu));
            return 2;
        }
        if (v < 0x10000u) {
            out[0] = char(0xE0u | (v >> 12));
            out[1] = char(0x80u | ((v >> 6) & 0x3Fu));
            out[2] = char(0x80u | (v & 0x3Fu));
            return 3;
        }
        out[0] = char(0xF0u | (v >> 18));
        out[1] = char(0x80u | ((v >> 12) & 0x3Fu));
        out[2] = char(0x80u | ((v >> 6) & 0x3Fu));
        out[3] = char(0x80u | (v & 0x3Fu));
        return 4;
    }

    Array<char32_t> utf8ToCodePoints(StringView s) {
        Array<char32_t> out;
        out.reserve(s.size());
        bool bad = false;
        size_t pos = 0;
        while (pos < s.size()) {
            const size_t at = pos;
            const char32_t c = decodeUtf8(s, &pos);
            // 글 안의 U+FFFD 그 자체(EF BF BD)는 잘못이 아님 — 한 바이트만 넘겼을 때가 잘못된 열.
            if (c == REPLACEMENT_CHARACTER && pos == at + 1) { bad = true; }
            out.pushBack(c);
        }
        if (bad) { YR_DEBUG_ALERT("utf8ToCodePoints: 잘못된 UTF-8 열을 U+FFFD 로 바꿈, 바이트 수", s.size()); }
        return out;
    }

    String codePointsToUtf8(const char32_t* p, size_t n) {
        String out;
        out.reserve(n);
        bool bad = false;
        char buf[4];
        for (size_t i = 0; i < n; ++i) {
            const uint32_t v = uint32_t(p[i]);
            if (v > 0x10FFFFu || (v >= 0xD800u && v <= 0xDFFFu)) { bad = true; }
            out.append(buf, encodeUtf8(p[i], buf));
        }
        if (bad) { YR_DEBUG_ALERT("codePointsToUtf8: 대리 영역·0x10FFFF 넘는 코드 포인트를 U+FFFD 로 바꿈, 수", n); }
        return out;
    }

    WideString utf8ToWide(StringView s) {
        WideString w;
        if (s.empty()) { return w; }
        w.units_.reserve(s.size() + 1);
        bool bad = false;
        size_t pos = 0;
        while (pos < s.size()) {
            const size_t at = pos;
            const char32_t c = decodeUtf8(s, &pos);
            if (c == REPLACEMENT_CHARACTER && pos == at + 1) { bad = true; }
            if constexpr (sizeof(wchar_t) == 2) {
                const uint32_t v = uint32_t(c);
                if (v >= 0x10000u) {
                    w.units_.pushBack(wchar_t(0xD800u + ((v - 0x10000u) >> 10)));
                    w.units_.pushBack(wchar_t(0xDC00u + ((v - 0x10000u) & 0x3FFu)));
                }
                else { w.units_.pushBack(wchar_t(v)); }
            }
            else { w.units_.pushBack(wchar_t(c)); }
        }
        w.units_.pushBack(L'\0');
        if (bad) { YR_DEBUG_ALERT("utf8ToWide: 잘못된 UTF-8 열을 U+FFFD 로 바꿈, 바이트 수", s.size()); }
        return w;
    }

    String wideToUtf8(const wchar_t* p, size_t n) {
        String out;
        out.reserve(n);
        bool bad = false;
        char buf[4];
        for (size_t i = 0; i < n; ++i) {
            uint32_t v = uint32_t(p[i]);
            if constexpr (sizeof(wchar_t) == 2) {
                v &= 0xFFFFu;
                if (v >= 0xD800u && v <= 0xDBFFu && i + 1 < n && (uint32_t(p[i + 1]) & 0xFFFFu) >= 0xDC00u && (uint32_t(p[i + 1]) & 0xFFFFu) <= 0xDFFFu) {
                    v = 0x10000u + ((v - 0xD800u) << 10) + ((uint32_t(p[i + 1]) & 0xFFFFu) - 0xDC00u);
                    ++i;
                }
                // 짝 없는 대리 단위는 U+FFFD(한 단위만 넘김).
                else if (v >= 0xD800u && v <= 0xDFFFu) { bad = true; v = uint32_t(REPLACEMENT_CHARACTER); }
            }
            else if (v > 0x10FFFFu || (v >= 0xD800u && v <= 0xDFFFu)) {
                bad = true;
                v = uint32_t(REPLACEMENT_CHARACTER);
            }
            out.append(buf, encodeUtf8(char32_t(v), buf));
        }
        if (bad) { YR_DEBUG_ALERT("wideToUtf8: 잘못된 wide 단위를 U+FFFD 로 바꿈, 단위 수", n); }
        return out;
    }

    NativeString utf8ToNative(StringView s) {
#if defined(_WIN32)
        return utf8ToWide(s);
#else
        return String(s);
#endif
    }

    String nativeToUtf8(const NativeChar* p, size_t n) {
#if defined(_WIN32)
        return wideToUtf8(p, n);
#else
        return String(p, n);
#endif
    }

}
