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
        carets_.clear();
        strikes_.clear();
        contentX_ = contentY_ = contentWidth_ = contentHeight_ = 0.0f;
        layoutSize_ = 0.0f;
        overflowed_ = false;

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
            || (o.verticalAlign != TextVerticalAlign::TOP && o.verticalAlign != TextVerticalAlign::MIDDLE && o.verticalAlign != TextVerticalAlign::BOTTOM)
            || (o.overflow != TextOverflow::NONE && o.overflow != TextOverflow::CLIP && o.overflow != TextOverflow::ELLIPSIS && o.overflow != TextOverflow::SHRINK)
            || (o.shrinkFallback != TextOverflow::NONE && o.shrinkFallback != TextOverflow::CLIP && o.shrinkFallback != TextOverflow::ELLIPSIS)) {
            YR_DEBUG_ALERT("TextLayout: enum value", uint32_t(o.mode), uint32_t(o.direction), uint32_t(o.horizontalAlign), uint32_t(o.verticalAlign),
                uint32_t(o.overflow), uint32_t(o.shrinkFallback));
            return Result::INVALID_ARGUMENT;
        }
        const bool shrink = o.overflow == TextOverflow::SHRINK;
        if(shrink && (!std::isfinite(o.minSize) || o.minSize <= 0.0f || o.minSize > o.size)) {
            YR_DEBUG_ALERT("TextLayout: minSize must be in (0, size] for SHRINK", o.minSize, o.size);
            return Result::INVALID_ARGUMENT;
        }
        const bool vertical = o.direction == TextDirection::VERTICAL;
        const Font& first = *o.fonts[0];
        if(vertical && !first.hasVertical()) {
            YR_DEBUG_ALERT("TextLayout: vertical layout needs vertical metrics in the first font");
            return Result::INVALID_ARGUMENT;
        }
        const bool bitmap = o.mode == FontStrikeMode::BITMAP;
        // 맞지 않을 때 쓰는 넘침 방식(줄이기는 최소 크기에서도 넘칠 때 shrinkFallback).
        const TextOverflow fallback = shrink ? o.shrinkFallback : o.overflow;

        // ---- 1. 코드 포인트마다 글꼴·글리프·전진폭(UTF-8 풀기, 대체 사슬, 세로 대체·돌림) ----
        // 말줄임을 쓸 수 있으면 끝에 U+2026 을 하나 더 재어 따로 둡니다(같은 대체 사슬·굽기 검사를 거침).
        strikes_.assign(o.fontCount, FONT_NO_STRIKE);
        const unsigned char* s = reinterpret_cast<const unsigned char*>(text);
        size_t at = 0;
        bool ellipsisPending = fallback == TextOverflow::ELLIPSIS;
        for(;;) {
            uint32_t begin, cp;
            if(at < size) {
                // UTF-8 하나. 잘못된 열(넘친 길이·짧은 꼴·대리 쌍·0x10FFFF 넘음·잘린 끝)은 U+FFFD 로 보고 한 바이트만 넘깁니다.
                begin = uint32_t(at);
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
            }
            else if(ellipsisPending) {
                ellipsisPending = false;
                begin = uint32_t(size);
                cp = 0x2026u;
            }
            else { break; }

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
            const float perEm = 1.0f / float(f.unitsPerEm());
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
                    it.advance = f.hasVertical() ? float(f.glyph(g).verticalAdvance) * perEm : float(f.ascent() - f.descent()) * perEm;
                }
                else {
                    it.rotated = true;
                    it.advance = float(f.glyph(g).advance) * perEm;
                }
            }
            else {
                it.advance = float(f.glyph(g).advance) * perEm;
            }
            it.glyph = g;
            it.font = uint16_t(fi);
            items_.push_back(it);
        }
        Item ellipsis{};
        const bool hasEllipsis = fallback == TextOverflow::ELLIPSIS;
        if(hasEllipsis) {
            ellipsis = items_.back();
            items_.pop_back();
        }

        // ---- 2. 줄 나누기(탐욕) + 줄이기 ----
        // 줄 안에서 i 번째 글자의 펜 = 앞 글자의 펜 + 앞 전진폭 + 커닝 + 자간. 줄이기는 크기만 바꿔 줄바꿈을 다시 합니다.
        const float limit = vertical ? o.height : o.width;          // 줄 방향 상자(줄 길이 제한)
        const float blockLimit = vertical ? o.width : o.height;     // 줄을 쌓는 방향 상자
        const float firstPerEm = 1.0f / float(first.unitsPerEm());
        float ascentEm, descentEm, pitchEm;   // 줄 방향에 수직인 축(em 단위): 앞쪽 끝 ~ 펜 선, 펜 선 ~ 뒤쪽 끝, 줄 간격
        if(vertical) {
            ascentEm = float(first.verticalAscent()) * firstPerEm;     // 가운데 선에서 오른쪽 끝(vhea)
            descentEm = -float(first.verticalDescent()) * firstPerEm;  // 가운데 선에서 왼쪽 끝
            pitchEm = float(first.verticalAscent() - first.verticalDescent() + first.verticalLineGap()) * firstPerEm * o.lineSpacing;
        }
        else {
            ascentEm = float(first.ascent()) * firstPerEm;
            descentEm = -float(first.descent()) * firstPerEm;
            pitchEm = float(first.ascent() - first.descent() + first.lineGap()) * firstPerEm * o.lineSpacing;
        }
        struct Span {
            uint32_t begin, end;   // items_ 의 [begin, end)
            float extent;          // 끝 공백 뺀 길이(말줄임이면 말줄임표까지)
            bool ellipsis;         // 끝에 말줄임표를 놓음
            float ellipsisPen;     // 말줄임표의 펜(줄 안)
        };
        std::vector<Span> spans;
        std::vector<float> candidates;          // 비트맵 줄이기: 쓰인 글꼴 모두에 있는 더 작은 구운 크기(큰 것부터)
        size_t nextCandidate = 0;
        constexpr int SHRINK_STEPS = 12;        // SDF 줄이기 이분 탐색 횟수((size − minSize) / 4096 까지)
        constexpr int SHRINK_FINAL = 1000;
        int searchStep = -1;                    // −1: 요청 크기로 해 봄, 0: 최소 크기로 해 봄, 1~: 이분 탐색, SHRINK_FINAL: 찾은 크기로 다시
        float lo = 0.0f, hi = 0.0f;
        float sz = o.size;
        bool fits = true;
        const uint32_t count = uint32_t(items_.size());
        for(;;) {
            spans.clear();
            const float tracking = o.letterSpacing * sz;
            uint32_t lineBegin = 0;
            uint32_t i = 0;
            float pen = 0.0f, extent = 0.0f;
            uint32_t breakAt = 0;          // 이 줄에서 마지막으로 끊을 수 있는 자리(그 앞에서 끊음). 0 또는 lineBegin 이면 없음
            float breakExtent = 0.0f;      // 그 자리에서 끊었을 때의 줄 길이
            while(i < count) {
                const Item& it = items_[i];
                if(it.kind == ITEM_NEWLINE) {
                    spans.push_back({ lineBegin, i, extent, false, 0.0f });
                    lineBegin = i + 1;
                    i = lineBegin;
                    pen = extent = 0.0f;
                    breakAt = 0;
                    continue;
                }
                float start = pen;
                if(i > lineBegin) {
                    const Item& prev = items_[i - 1];
                    start += prev.advance * sz + tracking;
                    if(o.kerning && prev.font == it.font && prev.rotated == it.rotated && (!vertical || it.rotated)) {
                        const Font& f = *o.fonts[it.font];
                        start += float(f.kerning(prev.glyph, it.glyph)) * (sz / float(f.unitsPerEm()));
                    }
                    // 끊을 자리: 공백 뒤의 공백 아닌 글자 앞, 또는 CJK 글자의 앞뒤(공백 앞은 아님 — 공백은 줄 끝에 매답니다).
                    if(it.kind != ITEM_SPACE && (prev.kind == ITEM_SPACE || prev.kind == ITEM_CJK || it.kind == ITEM_CJK)) {
                        breakAt = i;
                        breakExtent = extent;
                    }
                }
                const float end = start + it.advance * sz;
                if(o.wrap && it.kind != ITEM_SPACE && limit > 0.0f && end > limit && i > lineBegin) {
                    if(breakAt > lineBegin) {
                        spans.push_back({ lineBegin, breakAt, breakExtent, false, 0.0f });
                        lineBegin = breakAt;
                    }
                    else {
                        spans.push_back({ lineBegin, i, extent, false, 0.0f });   // 줄보다 긴 한 단어: 넘는 글자 앞에서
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
            spans.push_back({ lineBegin, count, extent, false, 0.0f });

            // 맞는지: 줄 방향은 가장 긴 줄, 쌓는 방향은 줄 묶음(상자 축이 0 이면 그 축은 늘 맞음).
            float longest = 0.0f;
            for(const Span& sp : spans) { longest = std::max(longest, sp.extent); }
            const float blockSize = (float(spans.size() - 1) * pitchEm + ascentEm + descentEm) * sz;
            fits = (limit <= 0.0f || longest <= limit) && (blockLimit <= 0.0f || blockSize <= blockLimit);

            if(!shrink || searchStep == SHRINK_FINAL) { break; }
            if(bitmap) {
                // 구운 크기 단계로 내려갑니다(큰 것부터 처음 맞는 것). 다 안 맞으면 가장 작은 단계에서 멈춤.
                if(fits) { break; }
                if(searchStep < 0) {
                    searchStep = 0;
                    const Font* used = nullptr;
                    for(uint32_t k = 0; k < o.fontCount && !used; ++k) {
                        if(strikes_[k] != FONT_NO_STRIKE) { used = o.fonts[k]; }
                    }
                    for(uint32_t k = 0; used && k < used->strikeCount(); ++k) {
                        const FontStrike& st = used->strike(k);
                        if(st.mode != FontStrikeMode::BITMAP || st.emPixels >= o.size || st.emPixels < o.minSize) { continue; }
                        bool everywhere = true;
                        for(uint32_t m = 0; m < o.fontCount; ++m) {
                            if(strikes_[m] != FONT_NO_STRIKE && o.fonts[m]->findStrike(FontStrikeMode::BITMAP, st.emPixels) == FONT_NO_STRIKE) { everywhere = false; }
                        }
                        if(everywhere) { candidates.push_back(st.emPixels); }
                    }
                    std::sort(candidates.begin(), candidates.end(), [](float a, float b) { return a > b; });
                    candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
                }
                if(nextCandidate < candidates.size()) {
                    sz = candidates[nextCandidate++];
                    continue;
                }
                break;
            }
            // SDF: 연속. 요청 크기 → 최소 크기 → 그 사이 이분 탐색(맞는 가장 큰 크기).
            if(searchStep < 0) {
                if(fits) { break; }
                searchStep = 0;
                sz = o.minSize;
                continue;
            }
            if(searchStep == 0) {
                if(!fits) { break; }
                lo = o.minSize;
                hi = o.size;
                searchStep = 1;
                sz = 0.5f * (lo + hi);
                continue;
            }
            if(fits) { lo = sz; }
            else { hi = sz; }
            if(searchStep >= SHRINK_STEPS) {
                if(sz == lo) { break; }
                sz = lo;
                searchStep = SHRINK_FINAL;
                continue;
            }
            ++searchStep;
            sz = 0.5f * (lo + hi);
        }
        if(bitmap && sz != o.size) {
            for(uint32_t k = 0; k < o.fontCount; ++k) {
                if(strikes_[k] != FONT_NO_STRIKE) { strikes_[k] = o.fonts[k]->findStrike(FontStrikeMode::BITMAP, sz); }
            }
        }
        layoutSize_ = sz;
        overflowed_ = !fits;
        const float tracking = o.letterSpacing * sz;

        // ---- 2-2. 말줄임: 쌓는 방향으로 넘친 줄은 버리고 마지막 줄 끝에, 줄 방향으로 넘친 줄은 그 끝에 말줄임표 ----
        if(!fits && fallback == TextOverflow::ELLIPSIS) {
            const float lineH = (ascentEm + descentEm) * sz, pitch = pitchEm * sz;
            if(blockLimit > 0.0f && spans.size() > 1) {
                size_t keep = 1;
                if(pitch > 0.0f) {
                    while(keep < spans.size() && float(keep) * pitch + lineH <= blockLimit) { ++keep; }
                }
                else if(lineH <= blockLimit) { keep = spans.size(); }
                if(keep < spans.size()) {
                    spans.resize(keep);
                    spans.back().ellipsis = true;
                }
            }
            for(Span& sp : spans) {
                if(limit > 0.0f && sp.extent > limit) { sp.ellipsis = true; }
                if(!sp.ellipsis) { continue; }
                // 말줄임표가 들어가는 가장 긴 앞부분(공백 아닌 글자에서 끝남). 줄 방향 상자가 0 이면 줄 전체.
                const float ellipsisAdvance = ellipsis.advance * sz;
                float pen = 0.0f;
                uint32_t keepEnd = sp.begin;
                float keepExtent = 0.0f;
                bool any = false;
                for(uint32_t i = sp.begin; i < sp.end; ++i) {
                    const Item& it = items_[i];
                    if(i > sp.begin) {
                        const Item& prev = items_[i - 1];
                        pen += prev.advance * sz + tracking;
                        if(o.kerning && prev.font == it.font && prev.rotated == it.rotated && (!vertical || it.rotated)) {
                            const Font& f = *o.fonts[it.font];
                            pen += float(f.kerning(prev.glyph, it.glyph)) * (sz / float(f.unitsPerEm()));
                        }
                    }
                    if(it.kind == ITEM_SPACE) { continue; }
                    const float end = pen + it.advance * sz;
                    if(limit > 0.0f && end + tracking + ellipsisAdvance > limit) { break; }
                    keepEnd = i + 1;
                    keepExtent = end;
                    any = true;
                }
                sp.end = keepEnd;
                sp.ellipsisPen = any ? keepExtent + tracking : 0.0f;
                sp.extent = sp.ellipsisPen + ellipsisAdvance;
            }
        }

        // ---- 3. 줄 자리·정렬(첫 글꼴의 지표) ----
        const float lineAscent = ascentEm * sz, lineDescent = descentEm * sz, pitch = pitchEm * sz;
        float longest = 0.0f;
        for(const Span& sp : spans) { longest = std::max(longest, sp.extent); }
        const float blockSize = float(spans.size() - 1) * pitch + lineAscent + lineDescent;
        const float boxInline = limit > 0.0f ? limit : longest;
        const float boxBlock = blockLimit > 0.0f ? blockLimit : blockSize;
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

        // ---- 4. 사각형(줄마다 글자, 말줄임이면 끝에 말줄임표) ----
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
            const uint32_t last = sp.end + (sp.ellipsis ? 1u : 0u);
            for(uint32_t i = sp.begin; i < last; ++i) {
                const bool isEllipsis = i == sp.end;
                const Item& it = isEllipsis ? ellipsis : items_[i];
                if(isEllipsis) { pen = sp.ellipsisPen; }
                else if(i > sp.begin) {
                    const Item& prev = items_[i - 1];
                    pen += prev.advance * sz + tracking;
                    if(o.kerning && prev.font == it.font && prev.rotated == it.rotated && (!vertical || it.rotated)) {
                        const Font& f = *o.fonts[it.font];
                        pen += float(f.kerning(prev.glyph, it.glyph)) * (sz / float(f.unitsPerEm()));
                    }
                }
                if(o.collectCarets && !isEllipsis) {
                    carets_.push_back(vertical ? TextCaret{ it.textOffset, line.x, line.y + pen } : TextCaret{ it.textOffset, line.x + pen, line.y });
                }
                const Font& f = *o.fonts[it.font];
                const uint32_t strike = strikes_[it.font];
                const FontGlyphRect& r = f.glyphRect(strike, it.glyph);
                if(r.page == FONT_NO_PAGE) { continue; }
                const FontStrike& st = f.strike(strike);
                const float q = bitmap ? 1.0f : sz / st.emPixels;   // 굽기 픽셀 → 화면 픽셀
                const float scale = sz / float(f.unitsPerEm());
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
                gq.textOffset = isEllipsis ? line.textEnd : it.textOffset;
                quads_.push_back(gq);
            }
            line.quadCount = uint32_t(quads_.size()) - line.firstQuad;
            if(o.collectCarets) {
                // 줄 끝: 마지막 글자의 펜 + 전진폭(빈 줄은 펜 0)
                float pe = 0.0f;
                if(sp.end > sp.begin) {
                    const TextCaret& lastCaret = carets_.back();
                    pe = (vertical ? lastCaret.y - line.y : lastCaret.x - line.x) + items_[sp.end - 1].advance * sz;
                }
                carets_.push_back(vertical ? TextCaret{ line.textEnd, line.x, line.y + pe } : TextCaret{ line.textEnd, line.x + pe, line.y });
            }
            lines_.push_back(line);
        }

        // ---- 5. 자르기: 상자 밖을 잘라 냄(uv 도 같은 비율로). 상자 축이 0 이면 그 축은 자르지 않음 ----
        // CLIP 은 늘(잉크가 펜 기준 상자를 조금 넘는 것도), 줄이기의 CLIP 은 최소 크기에서도 넘칠 때만.
        if(o.overflow == TextOverflow::CLIP || (shrink && !fits && fallback == TextOverflow::CLIP)) {
            const float x1 = o.width, y1 = o.height;
            uint32_t w = 0;
            for(TextLine& line : lines_) {
                const uint32_t firstOut = w;
                for(uint32_t k = line.firstQuad; k < line.firstQuad + line.quadCount; ++k) {
                    GlyphQuad q = quads_[k];
                    // 화면 x·y 가 어느 uv 끝에 닿는지: 돌리지 않았으면 x → u0~u1, y → v0~v1. 돌렸으면 x → v1~v0, y → u0~u1.
                    if(x1 > 0.0f) {
                        if(q.x < 0.0f && q.width > 0.0f) {
                            const float f = -q.x / q.width;
                            if(q.rotated) { q.v1 -= (q.v1 - q.v0) * f; } else { q.u0 += (q.u1 - q.u0) * f; }
                            q.width += q.x;
                            q.x = 0.0f;
                        }
                        if(q.x + q.width > x1 && q.width > 0.0f) {
                            const float f = (q.x + q.width - x1) / q.width;
                            if(q.rotated) { q.v0 += (q.v1 - q.v0) * f; } else { q.u1 -= (q.u1 - q.u0) * f; }
                            q.width = x1 - q.x;
                        }
                    }
                    if(y1 > 0.0f) {
                        if(q.y < 0.0f && q.height > 0.0f) {
                            const float f = -q.y / q.height;
                            if(q.rotated) { q.u0 += (q.u1 - q.u0) * f; } else { q.v0 += (q.v1 - q.v0) * f; }
                            q.height += q.y;
                            q.y = 0.0f;
                        }
                        if(q.y + q.height > y1 && q.height > 0.0f) {
                            const float f = (q.y + q.height - y1) / q.height;
                            if(q.rotated) { q.u1 -= (q.u1 - q.u0) * f; } else { q.v1 -= (q.v1 - q.v0) * f; }
                            q.height = y1 - q.y;
                        }
                    }
                    if(q.width > 0.0f && q.height > 0.0f) { quads_[w++] = q; }
                }
                line.firstQuad = firstOut;
                line.quadCount = w - firstOut;
            }
            quads_.resize(w);
        }
        return Result::OK;
    }
}
