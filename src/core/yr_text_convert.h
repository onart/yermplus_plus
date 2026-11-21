#ifndef YR_TEXT_CONVERT_H_
#define YR_TEXT_CONVERT_H_

// 글 변환(spec-11 M0, std::filesystem::path 의 "플랫폼을 넘는 문자열 변환" 역할 자리). UTF-8 ↔ 네이티브 ↔ wide ↔ 유니코드 코드 포인트.
//
//   UTF-8         엔진의 글(String·StringView).
//   wide          wchar_t 열 — Windows 는 UTF-16(대리 쌍), POSIX 는 UTF-32. 그릇은 WideString(늘 널 끝).
//   네이티브      OS API 에 넘기는 꼴: Windows 는 wide(W API·std::filesystem::path 와 같은 꼴), POSIX 는 UTF-8 그대로.
//                 Windows 의 char 쪽(argv·getenv·콘솔·A API 의 시스템 코드 페이지)은 다루지 않습니다.
//   코드 포인트   char32_t 하나(U+0000~U+10FFFF, 대리 영역 빼고).
//
// 잘못된 열은 U+FFFD(REPLACEMENT_CHARACTER)로 보고 한 단위(UTF-8 은 한 바이트, UTF-16 은 한 단위)만 넘깁니다 — 글꼴(yr_text_layout.cpp)과
// 같은 규칙입니다. 잘못된 UTF-8: 이어짐 바이트로 시작·0xC0·0xC1·0xF5 이상·짧은 꼴(과잉 길이)·대리 영역·0x10FFFF 넘음·잘린 끝.
// 하나씩 함수(decodeUtf8·encodeUtf8)는 알림 없이 U+FFFD 만, 통짜 변환은 부른 번마다 잘못된 단위가 있으면 YR_DEBUG_ALERT 한 번.
// 구현은 OS API 없이 순수 코드이고 yr_text_convert.cpp 하나입니다(wchar_t 폭은 컴파일 때 고름).

#include <cstddef>

#include "yr_array.h"
#include "yr_string.h"

namespace yr {

    /// wide 글(wchar_t). 늘 널로 끝나 data()·cStr() 를 OS API 에 바로 넘길 수 있습니다. size() 는 널을 뺀 단위 수.
    /// 소유는 unique 입니다 — 이동만 되고, 복사는 clone() 으로.
    class WideString {
    public:
        WideString() noexcept = default;
        WideString(const wchar_t* p, size_t n);
        WideString(WideString&&) noexcept = default;
        WideString& operator=(WideString&&) noexcept = default;

        WideString clone() const { return WideString(data(), size()); }
        size_t size() const noexcept { return units_.empty() ? 0 : units_.size() - 1; }
        bool empty() const noexcept { return size() == 0; }
        const wchar_t* data() const noexcept { return units_.empty() ? L"" : units_.data(); }
        /// 널 종료 글.
        const wchar_t* cStr() const noexcept { return data(); }
        wchar_t operator[](size_t i) const noexcept { return data()[i]; }
        const wchar_t* begin() const noexcept { return data(); }
        const wchar_t* end() const noexcept { return data() + size(); }

    private:
        friend WideString utf8ToWide(StringView s);
        /// 비었거나, 단위 + 널 하나.
        Array<wchar_t> units_;
    };

#if defined(_WIN32)
    using NativeChar = wchar_t;
    using NativeString = WideString;
#else
    using NativeChar = char;
    using NativeString = String;
#endif

    constexpr char32_t REPLACEMENT_CHARACTER = 0xFFFD;

    /// s 의 *pos 바이트에서 코드 포인트 하나를 읽고 *pos 를 넘깁니다(잘못되면 U+FFFD·한 바이트). *pos 가 끝이면 0 을 돌려주고 그대로 둡니다.
    char32_t decodeUtf8(StringView s, size_t* pos) noexcept;
    /// c 를 UTF-8 로 out(4 바이트 자리)에 쓰고 쓴 바이트 수(1~4)를 돌려줍니다. 대리 영역·0x10FFFF 넘음은 U+FFFD 로 씁니다.
    size_t encodeUtf8(char32_t c, char* out) noexcept;

    Array<char32_t> utf8ToCodePoints(StringView s);
    String codePointsToUtf8(const char32_t* p, size_t n);
    WideString utf8ToWide(StringView s);
    String wideToUtf8(const wchar_t* p, size_t n);
    /// Windows 는 utf8ToWide, POSIX 는 복사.
    NativeString utf8ToNative(StringView s);
    /// Windows 는 wideToUtf8, POSIX 는 복사(검사 없음 — 바이트 그대로).
    String nativeToUtf8(const NativeChar* p, size_t n);

}

#endif
