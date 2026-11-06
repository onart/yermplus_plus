#ifndef YR_FONT_FORMAT_H_
#define YR_FONT_FORMAT_H_

// 구운 글꼴(.yrfont)의 형식 정의. 굽는 도구(H3)와 엔진(yr_font.h)이 함께 씁니다.
// 의존이 없어야 하므로 <cstdint> 말고는 아무것도 끌어오지 않습니다.
//
// 한 파일 = 글꼴 면(face) 하나. 리틀 엔디언 고정, 모든 필드는 4바이트 정렬, 페이지 데이터 시작도 4바이트 정렬입니다.
// 표는 아래 순서로 틈 없이 이어지고, 표의 자리는 머리의 개수로 셉니다(따로 적지 않음). 페이지 데이터는 표 뒤 아무 곳에나 둘 수 있고
// 자리는 FontPage 가 적습니다.
//
//   [FontFileHeader] [FontStrike × strikeCount] [FontGlyph × glyphCount] [FontGlyphRect × strikeCount × glyphCount]
//   [FontCodepoint × codepointCount] [FontKerning × kerningCount] [FontSubstitution × verticalSubstitutionCount]
//   [FontPage × pageCount] [페이지 데이터…]
//
// 단위: 글꼴 단위(font units)는 글꼴의 unitsPerEm 기준이고 y 는 위가 + 입니다(TrueType 그대로). 픽셀 단위는 굽기(strike)의 것이고
// y 는 아래가 + 입니다(아틀라스·화면). 글꼴 단위 → 픽셀은 × emPixels / unitsPerEm 입니다.
// 글리프는 번호로 담고, 코드 포인트는 FontCodepoint 표로 번호를 찾습니다(셰이핑 자리). 번호는 구운 글리프의 번호입니다:
// 굽는 도구(tools/yr_fontbake)는 고른 글리프를 글꼴의 글리프 번호 오름차순으로 0 부터 세고, 0 은 늘 .notdef 입니다.

#include <cstdint>

namespace yr {

    /// 'YRFN'(리틀 엔디언으로 읽은 값).
    constexpr uint32_t FONT_FILE_MAGIC = 0x4E465259u;
    /// 형식이 바뀌면 올립니다. 다르면 다시 굽습니다.
    constexpr uint32_t FONT_FILE_VERSION = 1;
    /// 세로쓰기 표(vhea·vmtx)가 있음. 없으면 세로 지표·글리프의 세로 값이 0 입니다.
    constexpr uint32_t FONT_FLAG_VERTICAL = 1u << 0;
    /// FontGlyphRect::page 가 이 값이면 그 굽기에 그릴 것이 없는 글리프(공백 등)입니다.
    constexpr uint16_t FONT_NO_PAGE = 0xFFFFu;

    /// 굽기 방식.
    enum class FontStrikeMode : uint32_t {
        /// 그 크기로 래스터한 커버리지(0 = 밖, 1 = 안). 구운 크기로만 그립니다(정수 픽셀에 맞춤).
        BITMAP,
        /// 단일 채널 부호 거리장. 값 v(0~1)에서 경계까지 거리(픽셀) = (v − sdfOnEdge) / sdfPixelScale, 안쪽이 + 입니다.
        SDF,
    };

    /// 아틀라스 페이지 데이터의 꼴.
    enum class FontPageEncoding : uint32_t {
        /// Basis Universal 파일(.basis, ETC1S 또는 UASTC LDR) 그대로. 크기·밉 수는 그 파일의 것이 FontPage 와 같아야 합니다.
        BASIS,
        /// 플랫폼 포맷 그대로(FontPage::format 의 TextureFormat, TextureCreationOptions::data 와 같은 배치). 플랫폼별 팩 자리입니다.
        RAW,
    };

    struct FontFileHeader {
        uint32_t magic;
        uint32_t version;
        /// 파일 전체 바이트 수.
        uint32_t fileSize;
        /// FONT_FLAG_* 의 합.
        uint32_t flags;
        /// 아래 지표는 글꼴 단위. 가로: hhea(ascent 는 +, descent 는 보통 −).
        int32_t unitsPerEm;
        int32_t ascent;
        int32_t descent;
        int32_t lineGap;
        /// 세로: vhea(FONT_FLAG_VERTICAL 일 때).
        int32_t verticalAscent;
        int32_t verticalDescent;
        int32_t verticalLineGap;
        uint32_t glyphCount;
        uint32_t strikeCount;
        uint32_t codepointCount;
        uint32_t kerningCount;
        uint32_t verticalSubstitutionCount;
        uint32_t pageCount;
        uint32_t reserved;
    };

    /// 굽기 하나(비트맵 크기 하나 또는 SDF 하나). 글리프 사각형은 굽기마다 한 벌입니다.
    struct FontStrike {
        FontStrikeMode mode;
        /// 1 em 의 픽셀 수(굽기 크기). 비트맵은 이 크기로만 그립니다.
        float emPixels;
        /// SDF 만: 경계의 값(0~1).
        float sdfOnEdge;
        /// SDF 만: 1 픽셀 거리가 바꾸는 값(0~1 단위).
        float sdfPixelScale;
        /// 글리프 사각형 둘레의 여백(픽셀). 사각형은 여백을 포함합니다.
        uint32_t padding;
        /// 이 굽기의 페이지(전역 번호 firstPage ~ firstPage + pageCount − 1).
        uint32_t firstPage;
        uint32_t pageCount;
        uint32_t reserved;
    };

    /// 글리프 하나의 지표(글꼴 단위, 굽기와 무관).
    struct FontGlyph {
        /// 가로 전진폭(hmtx).
        int16_t advance;
        int16_t leftBearing;
        /// 세로 전진폭·위 여백(vmtx, FONT_FLAG_VERTICAL 일 때).
        int16_t verticalAdvance;
        int16_t topBearing;
    };

    /// 굽기 하나에서 글리프 하나의 아틀라스 사각형(픽셀). 표는 굽기 순서로, 굽기 안에서 글리프 번호 순서입니다.
    struct FontGlyphRect {
        /// 전역 페이지 번호(그 굽기의 범위 안), 그릴 것이 없으면 FONT_NO_PAGE(나머지는 0).
        uint16_t page;
        uint16_t x;
        uint16_t y;
        uint16_t width;
        uint16_t height;
        /// 펜 위치(기준선 위의 점)에서 사각형 왼쪽 위까지(픽셀, y 아래가 +).
        int16_t offsetX;
        int16_t offsetY;
        uint16_t reserved;
    };

    /// 코드 포인트 → 글리프 번호. codepoint 오름차순(같은 값 없음).
    struct FontCodepoint {
        uint32_t codepoint;
        uint32_t glyph;
    };

    /// 커닝 쌍. pair = (앞 글리프 << 16) | 뒤 글리프, 오름차순(같은 값 없음). value 는 글꼴 단위로 전진폭에 더합니다.
    struct FontKerning {
        uint32_t pair;
        int32_t value;
    };

    /// 글리프 치환(세로 대체 `vert` 의 단일 치환). from 오름차순(같은 값 없음).
    struct FontSubstitution {
        uint32_t from;
        uint32_t to;
    };

    /// 아틀라스 페이지 하나.
    struct FontPage {
        FontPageEncoding encoding;
        /// RAW 만: TextureFormat 값. BASIS 는 0.
        uint32_t format;
        uint32_t width;
        uint32_t height;
        /// RAW 만: 밉 수준 수. BASIS 는 그 파일의 수준 수와 같아야 합니다.
        uint32_t mipLevels;
        /// 파일 시작에서 데이터까지(4 의 배수), 데이터 바이트 수.
        uint32_t offset;
        uint32_t size;
    };

    static_assert(sizeof(FontFileHeader) == 72, "FontFileHeader layout");
    static_assert(sizeof(FontStrike) == 32, "FontStrike layout");
    static_assert(sizeof(FontGlyph) == 8, "FontGlyph layout");
    static_assert(sizeof(FontGlyphRect) == 16, "FontGlyphRect layout");
    static_assert(sizeof(FontCodepoint) == 8 && sizeof(FontKerning) == 8 && sizeof(FontSubstitution) == 8, "table layout");
    static_assert(sizeof(FontPage) == 28, "FontPage layout");
}

#endif
