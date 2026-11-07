#include "yr_text_layout.h"

#include "../core/yr_log.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace yr {

    namespace {
        /// 줄바꿈 갈래.
        enum ItemKind : uint8_t {
            /// 공백 사이가 한 단어(라틴·한글·그 밖).
            ITEM_WORD,
            /// 끊을 자리. 줄 끝이면 줄 길이에 넣지 않습니다.
            ITEM_SPACE,
            /// 늘 끊음. 글리프 없음.
            ITEM_NEWLINE,
            /// 글자마다 앞뒤로 끊을 수 있음.
            ITEM_CJK,
        };

        struct CodepointRange { uint32_t first, last; };

        /// 글자마다 끊을 수 있는 글자: 한자·가나·CJK 문장 부호·전각 꼴(UI 축 9). 한글은 넣지 않습니다(어절 단위).
        constexpr CodepointRange BREAK_EACH[] = {
            { 0x2E80, 0x2FDF },   // CJK 부수 보충·강희 부수
            { 0x2FF0, 0x2FFF },   // 한자 구조 기술 문자
            { 0x3001, 0x303F },   // CJK 기호·문장 부호(U+3000 은 공백)
            { 0x3040, 0x30FF },   // 히라가나·가타카나
            { 0x31C0, 0x31FF },   // CJK 획·가타카나 음성 확장
            { 0x3400, 0x4DBF },   // 한자 확장 A
            { 0x4E00, 0x9FFF },   // 한자
            { 0xF900, 0xFAFF },   // 호환 한자
            { 0xFE30, 0xFE4F },   // CJK 호환 꼴
            { 0xFF01, 0xFF60 },   // 전각 꼴
            { 0xFF61, 0xFF9F },   // 반각 CJK 문장 부호·가타카나
            { 0xFFE0, 0xFFE6 },   // 전각 기호
            { 0x20000, 0x3FFFF }, // 한자 확장 B~
        };

        /// 세로에서 세우는 글자. 그 밖은 90° 돌립니다(UAX #50 의 U 를 범위로 줄인 것). 세로 대체가 있는 글리프는 범위와 무관하게 세웁니다.
        constexpr CodepointRange VERTICAL_UPRIGHT[] = {
            { 0x1100, 0x11FF },   // 한글 자모
            { 0x2E80, 0x2FFF },   // CJK 부수·한자 구조
            { 0x3000, 0x303F },   // CJK 기호·문장 부호
            { 0x3040, 0x30FF },   // 히라가나·가타카나
            { 0x3100, 0x312F },   // 주음 부호
            { 0x3130, 0x318F },   // 한글 호환 자모
            { 0x3190, 0x31FF },   // 간문·주음 확장·CJK 획·가타카나 음성 확장
            { 0x3200, 0x33FF },   // 원·괄호 CJK 문자, CJK 호환
            { 0x3400, 0x4DBF },   // 한자 확장 A
            { 0x4E00, 0x9FFF },   // 한자
            { 0xA960, 0xA97F },   // 한글 자모 확장 A
            { 0xAC00, 0xD7FF },   // 한글 음절, 한글 자모 확장 B
            { 0xF900, 0xFAFF },   // 호환 한자
            { 0xFE10, 0xFE1F },   // 세로 꼴
            { 0xFE30, 0xFE4F },   // CJK 호환 꼴
            { 0xFF01, 0xFF60 },   // 전각 꼴
            { 0xFFE0, 0xFFE6 },   // 전각 기호
            { 0x20000, 0x3FFFF }, // 한자 확장 B~
        };
    }

    uint32_t TextLayout::strikeOf(uint32_t font) const {
        return font < strikes_.size() ? strikes_[font] : FONT_NO_STRIKE;
    }

    TextLayout::Result TextLayout::layout(const char* text, size_t size, const TextLayoutOptions& o) {
        items_.clear();
        quads_.clear();
        lines_.clear();
        strikes_.clear();
        contentX_ = contentY_ = contentWidth_ = contentHeight_ = 0.0f;

        // ---- 검사(상태는 위에서 비운 것 말고 건드리지 않음) ----
        if(!o.fonts || o.fontCount == 0 || o.fontCount > 65536u) {
            YR_DEBUG_ALERT("TextLayout: font list", o.fontCount);
            return Result::INVALID_ARGUMENT;
        }
        for(uint32_t i = 0; i < o.fontCount; ++i) {
            if(!o.fonts[i] || !o.fonts[i]->isCreated()) {
                YR_DEBUG_ALERT("TextLayout: font not created", i);
                return Result::INVALID_ARGUMENT;
            }
        }
        if((!text && size > 0) || uint64_t(size) > 0xFFFFFFFFu) {
            YR_DEBUG_ALERT("TextLayout: text", size);
            return Result::INVALID_ARGUMENT;
        }
        if(!std::isfinite(o.size) || o.size <= 0.0f || !std::isfinite(o.width) || o.width < 0.0f || !std::isfinite(o.height) || o.height < 0.0f
            || !std::isfinite(o.lineSpacing) || o.lineSpacing < 0.0f || !std::isfinite(o.letterSpacing)) {
            YR_DEBUG_ALERT("TextLayout: size, box or spacing", o.size, o.width, o.height, o.lineSpacing, o.letterSpacing);
            return Result::INVALID_ARGUMENT;
        }
        if((o.mode != FontStrikeMode::BITMAP && o.mode != FontStrikeMode::SDF)
            || (o.direction != TextDirection::HORIZONTAL && o.direction != TextDirection::VERTICAL)
            || (o.horizontalAlign != TextHorizontalAlign::LEFT && o.horizontalAlign != TextHorizontalAlign::CENTER && o.horizontalAlign != TextHorizontalAlign::RIGHT)
            || (o.verticalAlign != TextVerticalAlign::TOP && o.verticalAlign != TextVerticalAlign::MIDDLE && o.verticalAlign != TextVerticalAlign::BOTTOM)) {
            YR_DEBUG_ALERT("TextLayout: enum value", uint32_t(o.mode), uint32_t(o.direction), uint32_t(o.horizontalAlign), uint32_t(o.verticalAlign));
            return Result::INVALID_ARGUMENT;
        }
        const bool vertical = o.direction == TextDirection::VERTICAL;
        const Font& first = *o.fonts[0];
        if(vertical && !first.hasVertical()) {
            YR_DEBUG_ALERT("TextLayout: vertical layout needs vertical metrics in the first font");
            return Result::INVALID_ARGUMENT;
        }
        const bool bitmap = o.mode == FontStrikeMode::BITMAP;

        // ---- 1. 코드 포인트마다 글꼴·글리프·전진폭(UTF-8 풀기, 대체 사슬, 세로 대체·돌림) ----
        strikes_.assign(o.fontCount, FONT_NO_STRIKE);
        const unsigned char* s = reinterpret_cast<const unsigned char*>(text);
        size_t at = 0;
        while(at < size) {
            // UTF-8 하나. 잘못된 열(넘친 길이·짧은 꼴·대리 쌍·0x10FFFF 넘음·잘린 끝)은 U+FFFD 로 보고 한 바이트만 넘깁니다.
            const uint32_t begin = uint32_t(at);
            uint32_t cp = 0xFFFDu;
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

            Item it{};
            it.textOffset = begin;
            it.textEnd = uint32_t(at);
            it.kind = ITEM_WORD;
            if(cp == '\n') {
                it.kind = ITEM_NEWLINE;
                it.glyph = FONT_NO_GLYPH;
                items_.push_back(it);
                continue;
            }
            if(cp < 0x20u && cp != '\t') { continue; }   // '\r' 와 그 밖의 C0 제어 문자는 버림
            if(cp == 0x7Fu) { continue; }
            if(cp == '\t') { cp = 0x20u; }
            if(cp == 0x20u || cp == 0x3000u) { it.kind = ITEM_SPACE; }
            else {
                for(const CodepointRange& r : BREAK_EACH) {
                    if(cp >= r.first && cp <= r.last) { it.kind = ITEM_CJK; break; }
                }
            }

            // 대체 사슬: 앞에서부터 글자가 있는 첫 글꼴. 어디에도 없으면 첫 글꼴의 .notdef.
            uint32_t fi = 0, g = 0;
            for(uint32_t i = 0; i < o.fontCount; ++i) {
                const uint32_t found = o.fonts[i]->glyphIndex(cp);
                if(found != FONT_NO_GLYPH) { fi = i; g = found; break; }
            }
            const Font& f = *o.fonts[fi];
            if(strikes_[fi] == FONT_NO_STRIKE) {
                strikes_[fi] = f.findStrike(o.mode, o.size);
                if(strikes_[fi] == FONT_NO_STRIKE) {
                    YR_DEBUG_ALERT("TextLayout: the font has no strike for this request (bake it)", fi, bitmap ? "bitmap" : "sdf", o.size);
                    items_.clear();
                    strikes_.clear();
                    return Result::NO_STRIKE;
                }
            }
            const float scale = o.size / float(f.unitsPerEm());
            if(vertical) {
                const uint32_t sub = f.verticalSubstitute(g);
                bool upright = sub != g;
                if(!upright) {
                    for(const CodepointRange& r : VERTICAL_UPRIGHT) {
                        if(cp >= r.first && cp <= r.last) { upright = true; break; }
                    }
                }
                if(upright) {
                    g = sub;
                    it.advance = f.hasVertical() ? float(f.glyph(g).verticalAdvance) * scale : float(f.ascent() - f.descent()) * scale;
                }
                else {
                    it.rotated = true;
                    it.advance = float(f.glyph(g).advance) * scale;
                }
            }
            else {
                it.advance = float(f.glyph(g).advance) * scale;
            }
            it.glyph = g;
            it.font = uint16_t(fi);
            items_.push_back(it);
        }

        // ---- 2. 줄 나누기(탐욕). 줄 안에서 i 번째 글자의 펜 = 앞 글자의 펜 + 앞 전진폭 + 커닝 + 자간 ----
        const float limit = vertical ? o.height : o.width;
        const float tracking = o.letterSpacing * o.size;
        struct Span { uint32_t begin, end; float extent; };   // items_ 의 [begin, end), 끝 공백 뺀 길이
        std::vector<Span> spans;
        {
            uint32_t lineBegin = 0;
            uint32_t i = 0;
            float pen = 0.0f, extent = 0.0f;
            uint32_t breakAt = 0;          // 이 줄에서 마지막으로 끊을 수 있는 자리(그 앞에서 끊음). 0 또는 lineBegin 이면 없음
            float breakExtent = 0.0f;      // 그 자리에서 끊었을 때의 줄 길이
            const uint32_t count = uint32_t(items_.size());
            while(i < count) {
                const Item& it = items_[i];
                if(it.kind == ITEM_NEWLINE) {
                    spans.push_back({ lineBegin, i, extent });
                    lineBegin = i + 1;
                    i = lineBegin;
                    pen = extent = 0.0f;
                    breakAt = 0;
                    continue;
                }
                float start = pen;
                if(i > lineBegin) {
                    const Item& prev = items_[i - 1];
                    start += prev.advance + tracking;
                    if(o.kerning && prev.font == it.font && prev.rotated == it.rotated && (!vertical || it.rotated)) {
                        const Font& f = *o.fonts[it.font];
                        start += float(f.kerning(prev.glyph, it.glyph)) * (o.size / float(f.unitsPerEm()));
                    }
                    // 끊을 자리: 공백 뒤의 공백 아닌 글자 앞, 또는 CJK 글자의 앞뒤(공백 앞은 아님 — 공백은 줄 끝에 매답니다).
                    if(it.kind != ITEM_SPACE && (prev.kind == ITEM_SPACE || prev.kind == ITEM_CJK || it.kind == ITEM_CJK)) {
                        breakAt = i;
                        breakExtent = extent;
                    }
                }
                const float end = start + it.advance;
                if(it.kind != ITEM_SPACE && limit > 0.0f && end > limit && i > lineBegin) {
                    if(breakAt > lineBegin) {
                        spans.push_back({ lineBegin, breakAt, breakExtent });
                        lineBegin = breakAt;
                    }
                    else {
                        spans.push_back({ lineBegin, i, extent });   // 줄보다 긴 한 단어: 넘는 글자 앞에서
                        lineBegin = i;
                    }
                    i = lineBegin;
                    pen = extent = 0.0f;
                    breakAt = 0;
                    continue;
                }
                pen = start;
                if(it.kind != ITEM_SPACE) { extent = end; }
                ++i;
            }
            spans.push_back({ lineBegin, count, extent });
        }

        // ---- 3. 줄 자리·정렬(첫 글꼴의 지표) ----
        const float firstScale = o.size / float(first.unitsPerEm());
        float lineAscent, lineDescent, pitch;   // 줄 방향에 수직인 축: 앞쪽 끝 ~ 펜 선, 펜 선 ~ 뒤쪽 끝, 줄 간격
        if(vertical) {
            lineAscent = float(first.verticalAscent()) * firstScale;     // 가운데 선에서 오른쪽 끝(vhea)
            lineDescent = -float(first.verticalDescent()) * firstScale;  // 가운데 선에서 왼쪽 끝
            pitch = float(first.verticalAscent() - first.verticalDescent() + first.verticalLineGap()) * firstScale * o.lineSpacing;
        }
        else {
            lineAscent = float(first.ascent()) * firstScale;
            lineDescent = -float(first.descent()) * firstScale;
            pitch = float(first.ascent() - first.descent() + first.lineGap()) * firstScale * o.lineSpacing;
        }
        float longest = 0.0f;
        for(const Span& sp : spans) { longest = std::max(longest, sp.extent); }
        const float blockSize = float(spans.size() - 1) * pitch + lineAscent + lineDescent;
        const float boxInline = limit > 0.0f ? limit : longest;
        const float boxBlockLimit = vertical ? o.width : o.height;
        const float boxBlock = boxBlockLimit > 0.0f ? boxBlockLimit : blockSize;
        const float inlineFactor = vertical
            ? (o.verticalAlign == TextVerticalAlign::TOP ? 0.0f : o.verticalAlign == TextVerticalAlign::MIDDLE ? 0.5f : 1.0f)
            : (o.horizontalAlign == TextHorizontalAlign::LEFT ? 0.0f : o.horizontalAlign == TextHorizontalAlign::CENTER ? 0.5f : 1.0f);
        const float blockFactor = vertical
            ? (o.horizontalAlign == TextHorizontalAlign::LEFT ? 0.0f : o.horizontalAlign == TextHorizontalAlign::CENTER ? 0.5f : 1.0f)
            : (o.verticalAlign == TextVerticalAlign::TOP ? 0.0f : o.verticalAlign == TextVerticalAlign::MIDDLE ? 0.5f : 1.0f);
        const float blockStart = (boxBlock - blockSize) * blockFactor;   // 묶음의 물리 앞 끝(가로: 위, 세로: 왼쪽)
        float inlineMin = boxInline;
        for(const Span& sp : spans) { inlineMin = std::min(inlineMin, (boxInline - sp.extent) * inlineFactor); }
        if(vertical) {
            contentX_ = blockStart;
            contentWidth_ = blockSize;
            contentY_ = inlineMin;
            contentHeight_ = longest;
        }
        else {
            contentY_ = blockStart;
            contentHeight_ = blockSize;
            contentX_ = inlineMin;
            contentWidth_ = longest;
        }

        // ---- 4. 사각형 ----
        lines_.reserve(spans.size());
        for(size_t l = 0; l < spans.size(); ++l) {
            const Span& sp = spans[l];
            TextLine line{};
            line.firstQuad = uint32_t(quads_.size());
            line.textBegin = sp.begin < items_.size() ? items_[sp.begin].textOffset : uint32_t(size);
            line.textEnd = sp.end > sp.begin ? items_[sp.end - 1].textEnd : line.textBegin;
            line.extent = sp.extent;
            const float inlineStart = (boxInline - sp.extent) * inlineFactor;
            if(vertical) {
                // 열은 오른쪽에서 왼쪽으로: 첫 열의 오른쪽 끝 = 묶음의 오른쪽 끝.
                line.x = blockStart + blockSize - lineAscent - float(l) * pitch;
                line.y = inlineStart;
            }
            else {
                line.x = inlineStart;
                line.y = blockStart + lineAscent + float(l) * pitch;
            }

            float pen = 0.0f;
            for(uint32_t i = sp.begin; i < sp.end; ++i) {
                const Item& it = items_[i];
                if(i > sp.begin) {
                    const Item& prev = items_[i - 1];
                    pen += prev.advance + tracking;
                    if(o.kerning && prev.font == it.font && prev.rotated == it.rotated && (!vertical || it.rotated)) {
                        const Font& f = *o.fonts[it.font];
                        pen += float(f.kerning(prev.glyph, it.glyph)) * (o.size / float(f.unitsPerEm()));
                    }
                }
                const Font& f = *o.fonts[it.font];
                const uint32_t strike = strikes_[it.font];
                const FontGlyphRect& r = f.glyphRect(strike, it.glyph);
                if(r.page == FONT_NO_PAGE) { continue; }
                const FontStrike& st = f.strike(strike);
                const float q = bitmap ? 1.0f : o.size / st.emPixels;   // 굽기 픽셀 → 화면 픽셀
                const float scale = o.size / float(f.unitsPerEm());
                GlyphQuad gq{};
                if(!vertical) {
                    float px = line.x + pen, py = line.y;
                    if(bitmap) { px = std::round(px); py = std::round(py); }
                    gq.x = px + float(r.offsetX) * q;
                    gq.y = py + float(r.offsetY) * q;
                    gq.width = float(r.width) * q;
                    gq.height = float(r.height) * q;
                }
                else if(it.rotated) {
                    // 가로 글자를 90° 시계 방향으로: 가로의 오른쪽(+x) → 화면 아래, 가로의 위 → 화면 오른쪽.
                    // 기준선은 em 상자 가운데((ascent + descent)/2 위)가 열 가운데 선에 오게 놓습니다.
                    float baseX = line.x - float(f.ascent() + f.descent()) * 0.5f * scale, py = line.y + pen;
                    if(bitmap) { baseX = std::round(baseX); py = std::round(py); }
                    gq.x = baseX - float(r.offsetY) * q - float(r.height) * q;
                    gq.y = py + float(r.offsetX) * q;
                    gq.width = float(r.height) * q;
                    gq.height = float(r.width) * q;
                    gq.rotated = true;
                }
                else {
                    // 세운 글자: 가로 원점을 열 가운데 − 가로 전진폭/2 에 둡니다. 위 끝은 vmtx 의 위 여백(사각형의 여백만큼 위로).
                    // 세로 표가 없는 대체 글꼴은 em 상자(위 끝 = ascent)로 놓습니다.
                    const FontGlyph& gm = f.glyph(it.glyph);
                    float px = line.x - float(gm.advance) * 0.5f * scale;
                    float top = line.y + pen;
                    if(f.hasVertical()) {
                        top += float(gm.topBearing) * scale;
                        if(bitmap) { px = std::round(px); top = std::round(top); }
                        gq.y = top - float(st.padding) * q;
                    }
                    else {
                        float base = top + float(f.ascent()) * scale;
                        if(bitmap) { px = std::round(px); base = std::round(base); }
                        gq.y = base + float(r.offsetY) * q;
                    }
                    gq.x = px + float(r.offsetX) * q;
                    gq.width = float(r.width) * q;
                    gq.height = float(r.height) * q;
                }
                const float pw = float(f.pageWidth(r.page)), ph = float(f.pageHeight(r.page));
                gq.u0 = float(r.x) / pw;
                gq.v0 = float(r.y) / ph;
                gq.u1 = float(r.x + r.width) / pw;
                gq.v1 = float(r.y + r.height) / ph;
                gq.font = it.font;
                gq.page = r.page;
                gq.glyph = it.glyph;
                gq.textOffset = it.textOffset;
                quads_.push_back(gq);
            }
            line.quadCount = uint32_t(quads_.size()) - line.firstQuad;
            lines_.push_back(line);
        }
        return Result::OK;
    }
}
