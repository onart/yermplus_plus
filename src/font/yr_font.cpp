#include "yr_font.h"

#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#if defined(YR_TEXTURE_TRANSCODE)   // YERM_TEXTURE_TRANSCODE 를 끄면 RAW 페이지만 읽음
// basisu 헤더는 원본 그대로 둡니다. 주석의 비 UTF-8 바이트(C4828)와 외부 코드의 경고를 이 include 에서만 끕니다.
#if defined(_MSC_VER) && !defined(__clang__)
#   pragma warning(push, 0)
#   pragma warning(disable: 4828)
#elif defined(__clang__) || defined(__GNUC__)
#   pragma GCC diagnostic push
#   pragma GCC diagnostic ignored "-Wall"
#   pragma GCC diagnostic ignored "-Wextra"
#endif
#include "../../externals/basisu/transcoder/basisu_transcoder.h"
#if defined(_MSC_VER) && !defined(__clang__)
#   pragma warning(pop)
#elif defined(__clang__) || defined(__GNUC__)
#   pragma GCC diagnostic pop
#endif
#endif // YR_TEXTURE_TRANSCODE

#include "../core/yr_algorithm.h"
#include <cmath>
#include <cstring>
#include <iterator>

namespace yr {

    namespace {
        /// 바이트에서 표 하나를 복사합니다(입력 정렬을 요구하지 않음). 자리는 부르는 쪽이 검사했습니다.
        template<class T>
        void copyTable(const uint8_t* bytes, uint64_t offset, uint32_t count, Array<T>* out) {
            out->resize(count);
            if(count) { std::memcpy(out->data(), bytes + offset, size_t(count) * sizeof(T)); }
        }

        /// 밉 m 까지의 데이터 바이트(TextureCreationOptions::data 규칙, 2D 한 장).
        uint64_t textureBytes(TextureFormat f, uint32_t width, uint32_t height, uint32_t mipLevels) {
            const uint32_t bw = formatBlockWidth(f), bh = formatBlockHeight(f);
            uint64_t total = 0;
            for(uint32_t m = 0; m < mipLevels; ++m) {
                const uint32_t w = yr::max(1u, width >> m), h = yr::max(1u, height >> m);
                total += uint64_t((w + bw - 1) / bw) * ((h + bh - 1) / bh) * formatBytes(f);
            }
            return total;
        }

        /// 목록에 둘 수 있는 변환 대상인가(변환 모듈이 없는 빌드도 목록 검사는 같음).
        bool isPageTarget(TextureFormat f) {
            return f == TextureFormat::BC4_UNORM || f == TextureFormat::EAC_R11_UNORM || f == TextureFormat::ASTC_4X4_UNORM || f == TextureFormat::R8_UNORM;
        }

#if defined(YR_TEXTURE_TRANSCODE)
        /// 목록에 둘 수 있는 변환 대상과 그 basisu 대상. 아니면 false.
        bool basisTarget(TextureFormat f, basist::transcoder_texture_format* out) {
            if(f == TextureFormat::BC4_UNORM) { *out = basist::transcoder_texture_format::cTFBC4_R; return true; }
            if(f == TextureFormat::EAC_R11_UNORM) { *out = basist::transcoder_texture_format::cTFETC2_EAC_R11; return true; }
            if(f == TextureFormat::ASTC_4X4_UNORM) { *out = basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA; return true; }
            if(f == TextureFormat::R8_UNORM) { *out = basist::transcoder_texture_format::cTFRGBA32; return true; }
            return false;
        }

        void initBasis() {
            static const bool done = (basist::basisu_transcoder_init(), true);   // 표 초기화는 한 번(정적 지역 변수의 초기화는 스레드 안전)
            (void)done;
        }
#endif
    }

    Font::Result Font::create(const FontCreationOptions& o, Font* out) {
        if(!out || !o.data || (o.formats && o.formatCount == 0) || (!o.formats && o.formatCount != 0)) { return Result::INVALID_ARGUMENT; }
        const uint8_t* bytes = static_cast<const uint8_t*>(o.data);
        if(o.size < sizeof(FontFileHeader)) { return Result::TRUNCATED; }
        FontFileHeader h;
        std::memcpy(&h, bytes, sizeof(h));
        if(h.magic != FONT_FILE_MAGIC) { return Result::BAD_MAGIC; }
        if(h.version != FONT_FILE_VERSION) { return Result::BAD_VERSION; }
        if(h.fileSize != o.size) { return Result::TRUNCATED; }
        // 커닝 쌍이 글리프 번호를 16비트로 담으므로 65536 개까지입니다(TrueType 의 상한과 같음).
        if(h.unitsPerEm <= 0 || h.glyphCount == 0 || h.glyphCount > 65536u || (h.flags & ~FONT_FLAG_VERTICAL) != 0) { return Result::CORRUPT; }

        // ---- 표의 자리(순서대로 틈 없이) ----
        const uint64_t strikeOffset = sizeof(FontFileHeader);
        const uint64_t glyphOffset = strikeOffset + uint64_t(h.strikeCount) * sizeof(FontStrike);
        const uint64_t rectOffset = glyphOffset + uint64_t(h.glyphCount) * sizeof(FontGlyph);
        const uint64_t codepointOffset = rectOffset + uint64_t(h.strikeCount) * h.glyphCount * sizeof(FontGlyphRect);
        const uint64_t kerningOffset = codepointOffset + uint64_t(h.codepointCount) * sizeof(FontCodepoint);
        const uint64_t substitutionOffset = kerningOffset + uint64_t(h.kerningCount) * sizeof(FontKerning);
        const uint64_t pageOffset = substitutionOffset + uint64_t(h.verticalSubstitutionCount) * sizeof(FontSubstitution);
        const uint64_t tablesEnd = pageOffset + uint64_t(h.pageCount) * sizeof(FontPage);
        if(tablesEnd > h.fileSize) { return Result::CORRUPT; }

        Font f;
        f.unitsPerEm_ = h.unitsPerEm;
        f.ascent_ = h.ascent;
        f.descent_ = h.descent;
        f.lineGap_ = h.lineGap;
        f.vertical_ = (h.flags & FONT_FLAG_VERTICAL) != 0;
        f.verticalAscent_ = h.verticalAscent;
        f.verticalDescent_ = h.verticalDescent;
        f.verticalLineGap_ = h.verticalLineGap;
        copyTable(bytes, strikeOffset, h.strikeCount, &f.strikes_);
        copyTable(bytes, glyphOffset, h.glyphCount, &f.glyphs_);
        copyTable(bytes, rectOffset, h.strikeCount * h.glyphCount, &f.rects_);
        copyTable(bytes, codepointOffset, h.codepointCount, &f.codepoints_);
        copyTable(bytes, kerningOffset, h.kerningCount, &f.kernings_);
        copyTable(bytes, substitutionOffset, h.verticalSubstitutionCount, &f.verticalSubstitutions_);
        Array<FontPage> pages;
        copyTable(bytes, pageOffset, h.pageCount, &pages);

        // ---- 값 검사 ----
        for(const FontPage& p : pages) {
            if(p.offset % 4 != 0 || p.offset < tablesEnd || uint64_t(p.offset) + p.size > h.fileSize || p.size == 0) { return Result::CORRUPT; }
            if(p.width == 0 || p.height == 0 || p.width % 4 != 0 || p.height % 4 != 0 || p.width > 65536u || p.height > 65536u) { return Result::CORRUPT; }
            if(p.encoding == FontPageEncoding::BASIS) {
                if(p.format != 0) { return Result::CORRUPT; }
            }
            else if(p.encoding == FontPageEncoding::RAW) {
                const TextureFormat tf = static_cast<TextureFormat>(p.format);
                if(p.format > static_cast<uint32_t>(TextureFormat::ASTC_4X4_SRGB) || tf == TextureFormat::NONE || isDepthFormat(tf)) { return Result::CORRUPT; }
                uint32_t maxMips = 1;
                for(uint32_t d = yr::max(p.width, p.height); d > 1; d >>= 1) ++maxMips;
                if(p.mipLevels == 0 || p.mipLevels > maxMips || textureBytes(tf, p.width, p.height, p.mipLevels) != p.size) { return Result::CORRUPT; }
            }
            else {
                return Result::CORRUPT;
            }
        }
        for(const FontStrike& s : f.strikes_) {
            if(s.mode != FontStrikeMode::BITMAP && s.mode != FontStrikeMode::SDF) { return Result::CORRUPT; }
            if(!std::isfinite(s.emPixels) || s.emPixels <= 0.0f) { return Result::CORRUPT; }
            if(s.mode == FontStrikeMode::SDF && (!std::isfinite(s.sdfOnEdge) || !std::isfinite(s.sdfPixelScale) || s.sdfPixelScale <= 0.0f)) {
                return Result::CORRUPT;
            }
            if(uint64_t(s.firstPage) + s.pageCount > h.pageCount) { return Result::CORRUPT; }
        }
        for(uint32_t si = 0; si < h.strikeCount; ++si) {
            const FontStrike& s = f.strikes_[si];
            for(uint32_t g = 0; g < h.glyphCount; ++g) {
                const FontGlyphRect& r = f.rects_[size_t(si) * h.glyphCount + g];
                if(r.page == FONT_NO_PAGE) { continue; }
                if(r.page < s.firstPage || r.page >= s.firstPage + s.pageCount) { return Result::CORRUPT; }
                const FontPage& p = pages[r.page];
                if(uint32_t(r.x) + r.width > p.width || uint32_t(r.y) + r.height > p.height) { return Result::CORRUPT; }
            }
        }
        for(size_t i = 0; i < f.codepoints_.size(); ++i) {
            if(f.codepoints_[i].glyph >= h.glyphCount || (i && f.codepoints_[i - 1].codepoint >= f.codepoints_[i].codepoint)) { return Result::CORRUPT; }
        }
        for(size_t i = 0; i < f.kernings_.size(); ++i) {
            const uint32_t pair = f.kernings_[i].pair;
            if((pair >> 16) >= h.glyphCount || (pair & 0xFFFFu) >= h.glyphCount || (i && f.kernings_[i - 1].pair >= pair)) { return Result::CORRUPT; }
        }
        for(size_t i = 0; i < f.verticalSubstitutions_.size(); ++i) {
            const FontSubstitution& v = f.verticalSubstitutions_[i];
            if(v.from >= h.glyphCount || v.to >= h.glyphCount || (i && f.verticalSubstitutions_[i - 1].from >= v.from)) { return Result::CORRUPT; }
        }

        // ---- 변환 대상(BASIS 페이지가 있을 때만) ----
        const auto firstBasis = yr::findIf(pages.begin(), pages.end(), [](const FontPage& p) { return p.encoding == FontPageEncoding::BASIS; });
        const bool anyBasis = firstBasis != pages.end();
#if defined(YR_TEXTURE_TRANSCODE)
        if(anyBasis) { initBasis(); }
#endif
        // 기본 표: UASTC 파일은 ASTC 를 맨 앞으로(UASTC → ASTC 4×4 는 거의 무손실, S23 실측에서 BC4·EAC 평균 오차의 0.4 배, spec-10 H6).
        // 모드는 첫 BASIS 페이지의 것(굽는 도구는 파일 하나를 한 모드로 구움). 머리가 깨졌으면 아래 페이지 검사가 CORRUPT 로 거릅니다.
        bool uastc = false;
#if defined(YR_TEXTURE_TRANSCODE)
        if(anyBasis && !o.formats) {
            basist::basisu_transcoder peek;
            const uint8_t* src = bytes + firstBasis->offset;
            uastc = peek.validate_header(src, firstBasis->size) && peek.get_basis_tex_format(src, firstBasis->size) == basist::basis_tex_format::cUASTC_LDR_4x4;
        }
#endif
        const TextureFormat* list = o.formats ? o.formats : uastc ? FONT_UASTC_DEFAULT_FORMATS : FONT_DEFAULT_FORMATS;
        const uint32_t listCount = o.formats ? o.formatCount : uint32_t(uastc ? std::size(FONT_UASTC_DEFAULT_FORMATS) : std::size(FONT_DEFAULT_FORMATS));
        for(uint32_t i = 0; i < listCount; ++i) {
            if(!isPageTarget(list[i])) { return Result::INVALID_ARGUMENT; }
        }
#if defined(YR_TEXTURE_TRANSCODE)
        TextureFormat target = TextureFormat::NONE;
        basist::transcoder_texture_format basisFormat = basist::transcoder_texture_format::cTFRGBA32;
        if(anyBasis) {
            for(uint32_t i = 0; i < listCount && target == TextureFormat::NONE; ++i) {
                if(Graphics::supportsFormat(list[i], FormatUsage::SAMPLED)) {
                    target = list[i];
                    basisTarget(target, &basisFormat);
                }
            }
            if(target == TextureFormat::NONE) { return Result::NO_FORMAT; }
        }
#else
        if(anyBasis) {
            LOGWITH("Font::create: compressed (BASIS) pages, but this build has no texture transcoder (YERM_TEXTURE_TRANSCODE=OFF)");
            return Result::NOT_BUILT;
        }
#endif
        for(const FontPage& p : pages) {
            if(p.encoding == FontPageEncoding::RAW && !Graphics::supportsFormat(static_cast<TextureFormat>(p.format), FormatUsage::SAMPLED)) {
                return Result::NO_FORMAT;
            }
        }

        // ---- 페이지 변환·올리기 ----
        f.pages_.reserve(pages.size());
        f.pageFormats_.reserve(pages.size());
        f.pageWidths_.reserve(pages.size());
        f.pageHeights_.reserve(pages.size());
        Array<uint8_t> pixels, level;
        for(const FontPage& p : pages) {
            const uint8_t* src = bytes + p.offset;
            TextureCreationOptions to;
            to.width = p.width;
            to.height = p.height;
            if(p.encoding == FontPageEncoding::RAW) {
                to.format = static_cast<TextureFormat>(p.format);
                to.mipLevels = p.mipLevels;
                to.data = src;
            }
#if defined(YR_TEXTURE_TRANSCODE)
            else {
                // 2D 한 장, ETC1S 또는 UASTC LDR 4×4, 크기·밉이 페이지와 맞는지 basisu 머리로 봅니다. 머리·자료의 CRC16 도 봅니다(파일 한 번 훑기).
                basist::basisu_transcoder t;
                basist::basisu_image_info info;
                if(!t.validate_header(src, p.size) || !t.validate_file_checksums(src, p.size, true)
                    || t.get_texture_type(src, p.size) != basist::cBASISTexType2D
                    || t.get_total_images(src, p.size) != 1 || !t.get_image_info(src, p.size, info, 0)) { return Result::CORRUPT; }
                const basist::basis_tex_format bf = t.get_basis_tex_format(src, p.size);
                if((bf != basist::basis_tex_format::cETC1S && bf != basist::basis_tex_format::cUASTC_LDR_4x4)
                    || info.m_orig_width != p.width || info.m_orig_height != p.height || info.m_total_levels == 0) { return Result::CORRUPT; }
                uint32_t maxMips = 1;
                for(uint32_t d = yr::max(p.width, p.height); d > 1; d >>= 1) ++maxMips;
                if(info.m_total_levels > maxMips || p.mipLevels != info.m_total_levels) { return Result::CORRUPT; }
                if(!t.start_transcoding(src, p.size)) { return Result::CORRUPT; }
                pixels.clear();
                for(uint32_t m = 0; m < info.m_total_levels; ++m) {
                    basist::basisu_image_level_info li;
                    const uint32_t w = yr::max(1u, p.width >> m), hh = yr::max(1u, p.height >> m);
                    if(!t.get_image_level_info(src, p.size, li, 0, m) || li.m_orig_width != w || li.m_orig_height != hh) { return Result::CORRUPT; }
                    if(target == TextureFormat::R8_UNORM) {
                        level.resize(size_t(w) * hh * 4);
                        if(!t.transcode_image_level(src, p.size, 0, m, level.data(), w * hh, basisFormat)) { return Result::TRANSCODE_FAILED; }
                        for(size_t i = 0; i < size_t(w) * hh; ++i) { pixels.pushBack(level[i * 4]); }   // R 성분
                    }
                    else {
                        const uint32_t blocks = ((w + 3) / 4) * ((hh + 3) / 4);
                        if(li.m_total_blocks != blocks) { return Result::CORRUPT; }
                        const size_t old = pixels.size();
                        pixels.resize(old + size_t(blocks) * formatBytes(target));
                        if(!t.transcode_image_level(src, p.size, 0, m, pixels.data() + old, blocks, basisFormat)) { return Result::TRANSCODE_FAILED; }
                    }
                }
                to.format = target;
                to.mipLevels = info.m_total_levels;
                to.data = pixels.data();
            }
#endif
            Texture tex = Graphics::createTexture(to);
            if(!tex) { return Result::GRAPHICS; }   // 결과·원인은 Graphics 에 남음
            f.pages_.pushBack(std::move(tex));
            f.pageFormats_.pushBack(to.format);
            f.pageWidths_.pushBack(p.width);
            f.pageHeights_.pushBack(p.height);
        }
        *out = std::move(f);
        return Result::OK;
    }

    uint32_t Font::glyphIndex(uint32_t codepoint) const {
        auto it = yr::lowerBound(codepoints_.begin(), codepoints_.end(), codepoint,
            [](const FontCodepoint& c, uint32_t v) { return c.codepoint < v; });
        return it != codepoints_.end() && it->codepoint == codepoint ? it->glyph : FONT_NO_GLYPH;
    }

    const FontGlyph& Font::glyph(uint32_t g) const {
        static const FontGlyph none{};
        if(g >= glyphs_.size()) {
            YR_DEBUG_ALERT("glyph out of range", g, glyphs_.size());
            return none;
        }
        return glyphs_[g];
    }

    int32_t Font::kerning(uint32_t first, uint32_t second) const {
        if(first > 0xFFFFu || second > 0xFFFFu) { return 0; }
        const uint32_t pair = (first << 16) | second;
        auto it = yr::lowerBound(kernings_.begin(), kernings_.end(), pair, [](const FontKerning& k, uint32_t v) { return k.pair < v; });
        return it != kernings_.end() && it->pair == pair ? it->value : 0;
    }

    uint32_t Font::verticalSubstitute(uint32_t g) const {
        auto it = yr::lowerBound(verticalSubstitutions_.begin(), verticalSubstitutions_.end(), g,
            [](const FontSubstitution& s, uint32_t v) { return s.from < v; });
        return it != verticalSubstitutions_.end() && it->from == g ? it->to : g;
    }

    uint32_t Font::findStrike(FontStrikeMode mode, float emPixels) const {
        for(uint32_t s = 0; s < strikes_.size(); ++s) {
            if(mode == FontStrikeMode::BITMAP) {
                if(strikes_[s].mode == FontStrikeMode::BITMAP && strikes_[s].emPixels == emPixels) { return s; }
            }
            else if(mode == FontStrikeMode::SDF) {
                if(strikes_[s].mode == FontStrikeMode::SDF) { return s; }
            }
            else {
                YR_DEBUG_ALERT("unknown strike mode", uint32_t(mode));
                return FONT_NO_STRIKE;
            }
        }
        return FONT_NO_STRIKE;
    }

    const FontStrike& Font::strike(uint32_t s) const {
        static const FontStrike none{};
        if(s >= strikes_.size()) {
            YR_DEBUG_ALERT("strike out of range", s, strikes_.size());
            return none;
        }
        return strikes_[s];
    }

    const FontGlyphRect& Font::glyphRect(uint32_t s, uint32_t g) const {
        static const FontGlyphRect none{ FONT_NO_PAGE, 0, 0, 0, 0, 0, 0, 0 };
        if(s >= strikes_.size() || g >= glyphs_.size()) {
            YR_DEBUG_ALERT("glyph rect out of range", s, g);
            return none;
        }
        return rects_[size_t(s) * glyphs_.size() + g];
    }

    const Texture& Font::page(uint32_t p) const {
        static const Texture none;
        if(p >= pages_.size()) {
            YR_DEBUG_ALERT("page out of range", p, pages_.size());
            return none;
        }
        return pages_[p];
    }

    TextureFormat Font::pageFormat(uint32_t p) const {
        if(p >= pageFormats_.size()) {
            YR_DEBUG_ALERT("page out of range", p, pageFormats_.size());
            return TextureFormat::NONE;
        }
        return pageFormats_[p];
    }

    uint32_t Font::pageWidth(uint32_t p) const {
        if(p >= pageWidths_.size()) {
            YR_DEBUG_ALERT("page out of range", p, pageWidths_.size());
            return 0;
        }
        return pageWidths_[p];
    }

    uint32_t Font::pageHeight(uint32_t p) const {
        if(p >= pageHeights_.size()) {
            YR_DEBUG_ALERT("page out of range", p, pageHeights_.size());
            return 0;
        }
        return pageHeights_[p];
    }
}
