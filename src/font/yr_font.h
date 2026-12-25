#ifndef YR_FONT_H_
#define YR_FONT_H_

// 구운 글꼴(.yrfont, 형식은 yr_font_format.h)을 읽어 표를 들고, 아틀라스 페이지를 GPU 텍스처로 올립니다(spec-10 H2).
//
//   FontCreationOptions o;
//   o.data = bytes; o.size = size;          // 임베드 배열이든 yr_file 로 읽은 바이트든 같은 길. 만든 뒤 놓아도 됩니다(표는 복사).
//   Font font;
//   if(Font::create(o, &font) != Font::Result::OK) { ... }
//   uint32_t g = font.glyphIndex(U'가');    // 없으면 FONT_NO_GLYPH
//
// 페이지 포맷 고르기: 윗단이 준 목록(없으면 UASTC 파일은 FONT_UASTC_DEFAULT_FORMATS, 그 밖은 FONT_DEFAULT_FORMATS)을 앞에서부터 보고 Graphics::supportsFormat(f, SAMPLED) 가 참인 첫 포맷으로
// 모든 BASIS 페이지를 변환합니다. 목록에 둘 수 있는 것은 단일 채널 대상 BC4_UNORM·EAC_R11_UNORM·ASTC_4X4_UNORM·R8_UNORM 입니다
// (ASTC 는 RGBA 블록이고 R 에 값이 들어감, R8 은 basisu 가 RGBA32 로 푼 R 성분). RAW 페이지는 고르지 않고 그 포맷 그대로 올립니다.
// 셰이더는 어느 포맷이든 .r 을 읽습니다.
//
// tick 스레드에서 부릅니다(Graphics::createTexture). 페이지 텍스처는 밉 그대로(BASIS 파일의 수준 수)이고 기본 샘플러는
// TextureCreationOptions 의 기본(SamplerCreationOptions{}, LINEAR)입니다. 비트맵을 정수 픽셀로 그리면 필터와 무관합니다.

#include "yr_font_format.h"
#include "../core/yr_gfx_resource.h"

#include <cstddef>
#include <cstdint>
#include "../core/yr_array.h"

namespace yr {

    /// glyphIndex 가 못 찾았을 때.
    constexpr uint32_t FONT_NO_GLYPH = 0xFFFFFFFFu;
    /// findStrike 가 못 찾았을 때.
    constexpr uint32_t FONT_NO_STRIKE = 0xFFFFFFFFu;

    /// 포맷 목록을 주지 않았을 때의 순서(spec-10 §0: PC 는 BC4, android 는 EAC R11). ETC1S 파일과 RAW 만 든 파일.
    constexpr TextureFormat FONT_DEFAULT_FORMATS[] = {
        TextureFormat::BC4_UNORM, TextureFormat::EAC_R11_UNORM, TextureFormat::ASTC_4X4_UNORM, TextureFormat::R8_UNORM };
    /// 포맷 목록을 주지 않았고 UASTC 파일(첫 BASIS 페이지가 UASTC)일 때의 순서. UASTC → ASTC 4×4 는 거의 무손실이라
    /// ASTC 를 받는 장치(모바일)에서는 그것을 고릅니다(spec-10 H6 S23 실측: BC4·EAC 평균 오차의 약 0.4 배, R8 과 거의 같음).
    constexpr TextureFormat FONT_UASTC_DEFAULT_FORMATS[] = {
        TextureFormat::ASTC_4X4_UNORM, TextureFormat::BC4_UNORM, TextureFormat::EAC_R11_UNORM, TextureFormat::R8_UNORM };

    struct FontCreationOptions {
        /// 구운 파일 바이트. 필수입니다.
        const void* data = nullptr;
        size_t size = 0;
        /// BASIS 페이지를 변환할 대상의 순서. nullptr 이면 FONT_UASTC_DEFAULT_FORMATS(UASTC 파일) 또는 FONT_DEFAULT_FORMATS.
        const TextureFormat* formats = nullptr;
        uint32_t formatCount = 0;
    };

    template<class T> struct AssetLoader;   // core/yr_asset_manager.h(로더는 yr_font_asset.h)

    /// 구운 글꼴 하나. 옮길 수만 있습니다.
    class Font {
        friend struct AssetLoader<Font>;
    public:
        enum class Result {
            OK,
            /// 머리보다 짧거나 머리의 파일 크기와 다름.
            TRUNCATED,
            /// 매직이 다름(.yrfont 가 아님).
            BAD_MAGIC,
            /// 형식 버전이 다름. 다시 구우십시오.
            BAD_VERSION,
            /// 표·페이지 자리가 파일 밖이거나, 값이 엉뚱함(정렬·범위·basis 파일 검사 실패 포함).
            CORRUPT,
            /// 옵션이 잘못됨(데이터 없음, 목록에 단일 채널 대상이 아닌 포맷).
            INVALID_ARGUMENT,
            /// 목록의 어느 포맷도 이 장치가 샘플링하지 못함, 또는 RAW 페이지의 포맷을 샘플링하지 못함.
            NO_FORMAT,
            /// basisu 변환 실패.
            TRANSCODE_FAILED,
            /// 텍스처 생성 실패. Graphics::lastResult()·lastReason() 을 보십시오.
            GRAPHICS,
            /// BASIS 페이지가 있는데 이 빌드에 텍스처 압축 변환 모듈이 없음(빌드 옵션 YERM_TEXTURE_TRANSCODE).
            NOT_BUILT,
        };

        Font() = default;
        ~Font() = default;
        Font(Font&&) noexcept = default;
        Font& operator=(Font&&) noexcept = default;
        Font(const Font&) = delete;
        Font& operator=(const Font&) = delete;

        /// 검사하고 표를 복사하고 페이지를 올립니다. 실패하면 out 은 건드리지 않습니다.
        static Result create(const FontCreationOptions& options, Font* out);

        bool isCreated() const noexcept { return unitsPerEm_ != 0; }

        // ---- 지표(글꼴 단위) ----
        int32_t unitsPerEm() const noexcept { return unitsPerEm_; }
        int32_t ascent() const noexcept { return ascent_; }
        int32_t descent() const noexcept { return descent_; }
        int32_t lineGap() const noexcept { return lineGap_; }
        bool hasVertical() const noexcept { return vertical_; }
        int32_t verticalAscent() const noexcept { return verticalAscent_; }
        int32_t verticalDescent() const noexcept { return verticalDescent_; }
        int32_t verticalLineGap() const noexcept { return verticalLineGap_; }

        // ---- 글리프 ----
        uint32_t glyphCount() const noexcept { return static_cast<uint32_t>(glyphs_.size()); }
        /// 코드 포인트의 글리프 번호. 없으면 FONT_NO_GLYPH.
        uint32_t glyphIndex(uint32_t codepoint) const;
        /// 글리프 지표. 범위 밖이면 알린 뒤 0 지표.
        const FontGlyph& glyph(uint32_t glyph) const;
        /// 앞·뒤 글리프 쌍의 커닝(글꼴 단위). 없으면 0.
        int32_t kerning(uint32_t first, uint32_t second) const;
        /// 세로 대체 글리프. 없으면 glyph 그대로.
        uint32_t verticalSubstitute(uint32_t glyph) const;

        // ---- 굽기·페이지 ----
        uint32_t strikeCount() const noexcept { return static_cast<uint32_t>(strikes_.size()); }
        /// 굽기 찾기(spec-10 Q7 사용 책임: 엔진은 구운 크기 밖을 메우지 않습니다).
        /// BITMAP: emPixels 가 정확히 같은 첫 굽기. SDF: 첫 SDF 굽기(SDF 는 글꼴마다 하나로 봅니다, emPixels 는 보지 않음).
        /// 없으면 FONT_NO_STRIKE.
        uint32_t findStrike(FontStrikeMode mode, float emPixels) const;
        /// 범위 밖이면 알린 뒤 0 으로 채운 굽기.
        const FontStrike& strike(uint32_t strike) const;
        /// 범위 밖이면 알린 뒤 page 가 FONT_NO_PAGE 인 사각형.
        const FontGlyphRect& glyphRect(uint32_t strike, uint32_t glyph) const;
        uint32_t pageCount() const noexcept { return static_cast<uint32_t>(pages_.size()); }
        /// 범위 밖이면 알린 뒤 빈 핸들.
        const Texture& page(uint32_t page) const;
        /// 페이지를 올린 포맷. 범위 밖이면 알린 뒤 NONE.
        TextureFormat pageFormat(uint32_t page) const;
        /// 페이지 크기(텍셀, 밉 0). 범위 밖이면 알린 뒤 0.
        uint32_t pageWidth(uint32_t page) const;
        uint32_t pageHeight(uint32_t page) const;

    private:
        int32_t unitsPerEm_ = 0, ascent_ = 0, descent_ = 0, lineGap_ = 0;
        int32_t verticalAscent_ = 0, verticalDescent_ = 0, verticalLineGap_ = 0;
        bool vertical_ = false;
        Array<FontStrike> strikes_;
        Array<FontGlyph> glyphs_;
        Array<FontGlyphRect> rects_;
        Array<FontCodepoint> codepoints_;
        Array<FontKerning> kernings_;
        Array<FontSubstitution> verticalSubstitutions_;
        Array<Texture> pages_;
        Array<TextureFormat> pageFormats_;
        Array<uint32_t> pageWidths_;
        Array<uint32_t> pageHeights_;
    };
}

#endif
