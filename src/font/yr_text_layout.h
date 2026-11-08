#ifndef YR_TEXT_LAYOUT_H_
#define YR_TEXT_LAYOUT_H_

// 글자 배치(spec-10 H4a): UTF-8 문자열을 글꼴 목록으로 재고 줄을 바꾸고 정렬해, 그릴 글리프 사각형 목록을 냅니다.
//
//   const Font* fonts[] = { &korean, &latin };       // 대체 사슬: 코드 포인트마다 앞에서부터 그 글자가 있는 글꼴
//   TextLayoutOptions o;
//   o.fonts = fonts; o.fontCount = 2;
//   o.mode = FontStrikeMode::BITMAP; o.size = 16;    // 비트맵은 구운 크기만(아래)
//   o.width = 200;                                   // 줄 길이 제한. 0 이면 줄바꿈은 '\n' 에서만
//   TextLayout layout;
//   if(layout.layout(text, std::strlen(text), o) != TextLayout::Result::OK) { ... }
//   for(const GlyphQuad& q : layout.quads()) { ... }  // fonts[q.font]->page(q.page) 의 (u0,v0)~(u1,v1) 를 (x,y,width,height) 에
//
// 좌표: 픽셀, 상자 왼쪽 위가 (0,0), y 는 아래가 +. 상자는 (width, height) 이고, 0 인 축은 내용의 크기를 상자 크기로 씁니다.
// 그릴 자리로 옮기는 것은 윗단 몫입니다(비트맵이면 정수만큼 옮겨야 선명합니다).
//
// 크기(spec-10 Q7 사용 책임): 엔진은 구운 크기 밖을 메우지 않습니다.
//   BITMAP: 쓰인 글꼴마다 emPixels == size 인 비트맵 굽기가 있어야 합니다. 없으면 알리고 NO_STRIKE 로 거절합니다.
//           글리프 자리는 정수 픽셀에 맞춥니다(펜 위치를 반올림, 사각형 크기는 굽기 그대로).
//   SDF:    쓰인 글꼴마다 SDF 굽기가 있어야 하고(글꼴마다 하나로 봄, 여럿이면 첫 것), size 는 아무 값이나 됩니다.
//           사각형은 size / 굽기의 emPixels 배로 늘립니다.
//   "쓰인 글꼴" = 이 문자열에서 글리프를 하나라도 낸 글꼴입니다. 지표만 쓰는 첫 글꼴은 굽기가 없어도 됩니다.
//
// 대체 사슬(Q6): 코드 포인트마다 fonts 를 앞에서부터 보고 glyphIndex 가 있는 첫 글꼴을 씁니다. 어디에도 없으면 첫 글꼴의 .notdef(글리프 0).
// 기준선·줄 높이·세로 줄 너비는 첫 글꼴의 지표로 정합니다. 글꼴마다 배율은 size / 그 글꼴의 unitsPerEm 입니다.
//
// 줄바꿈(UI 축 9 의 단순 규칙, UAX #14 아님):
//   - '\n' 에서 늘 끊습니다('\r' 와 그 밖의 C0 제어 문자는 버림, '\t' 는 공백 U+0020 글리프로).
//   - 공백(U+0020·'\t'·U+3000)은 끊을 자리이고, 줄 끝의 공백은 줄 길이에 넣지 않습니다(다음 줄은 공백 뒤 글자부터).
//   - 한자·가나·CJK 문장 부호·전각 꼴은 글자마다 앞뒤로 끊을 수 있습니다. 한글과 그 밖의 글자는 공백 사이가 한 단어(한글은 어절)입니다.
//   - 줄 길이를 넘는 한 단어는 넘는 글자 앞에서 끊습니다(줄의 첫 글자는 넘어도 둡니다).
//   - 줄 머리 금칙(닫는 괄호·마침표)은 나중입니다.
//
// 간격: 커닝은 같은 글꼴의 이웃 글리프 사이에만(가로, 그리고 세로 안의 돌린 글자끼리). 자간 = letterSpacing × size 를 줄 안의 이웃 글자 사이에 더합니다.
// 행간 = lineSpacing × 첫 글꼴의 줄 높이(가로: ascent − descent + lineGap, 세로: vhea 의 같은 합).
//
// 세로(TextDirection::VERTICAL): 글자는 위에서 아래로, 줄(열)은 오른쪽에서 왼쪽으로 나아갑니다. 줄바꿈·정렬은 축을 바꿔 그대로입니다
// (줄 길이 제한은 height, 줄 안 정렬은 verticalAlign, 줄 묶음 정렬은 horizontalAlign).
//   - 첫 글꼴은 세로 표(Font::hasVertical)가 있어야 합니다. 없으면 INVALID_ARGUMENT.
//   - 세운 글자: 세로 대체(`vert`)를 거친 글리프를 vmtx 로 놓습니다(열 가운데, 위 여백). 세로 표가 없는 대체 글꼴의 세운 글자는
//     전진폭 ascent − descent, 위 끝이 ascent 인 칸으로 놓습니다.
//   - 돌린 글자: 한글·한자·가나·CJK 기호·전각 꼴·세로 꼴이 아닌 글자(라틴 등)는 90° 시계 방향으로 돌려 가로 전진폭으로 놓습니다
//     (UAX #50 을 범위 표로 줄인 것). 글리프의 위가 오른쪽을 봅니다. GlyphQuad::rotated 가 참입니다.
//
// 넘침(spec-10 H4b, TextLayoutOptions::overflow). "넘친다" = 줄 방향 상자(가로 width·세로 height)보다 긴 줄이 있거나,
// 쌓는 방향 상자(가로 height·세로 width)보다 줄 묶음이 큼(펜 기준: 줄 높이 ascent − descent 와 줄 간격). 상자 축이 0 이면 그 축은 넘치지 않습니다.
//   NONE     그대로 둡니다(상자 밖에 그려짐).
//   CLIP     사각형을 상자 경계에서 잘라 냅니다(uv 도 같은 비율). 넘침과 무관하게 늘 자릅니다(잉크가 펜 상자를 조금 넘는 것도).
//   ELLIPSIS 넘치면: 쌓는 방향으로 넘치는 줄은 버리고 남은 마지막 줄 끝에, 줄 방향으로 넘치는 줄은 그 줄 끝에 말줄임표(U+2026)를 놓습니다.
//            말줄임표는 줄 방향 상자 안에 들도록 앞 글자를 덜어 내고(공백 아닌 글자에서 끝남), 다른 글자처럼 대체 사슬로 찾습니다
//            (어디에도 없으면 첫 글꼴의 .notdef — 굽기에 U+2026 을 넣으십시오). 말줄임을 쓸 수 있는 배치는 그 글꼴도 "쓰인 글꼴"입니다.
//   SHRINK   맞을 때까지 크기를 줄입니다(줄바꿈을 다시 하며). SDF 는 minSize ~ size 를 이분 탐색(12 회)해 맞는 가장 큰 크기,
//            비트맵은 쓰인 글꼴 모두에 있는 구운 크기 중 minSize 이상을 큰 것부터 내려갑니다. 최소 크기에서도 넘치면 그 크기로
//            shrinkFallback(NONE·CLIP·ELLIPSIS)을 씁니다. 쓴 크기는 layoutSize().
// 줄바꿈을 끄면(wrap = false) '\n' 에서만 줄이 바뀌고, 줄 방향 상자는 정렬과 넘침에만 씁니다(한 줄 라벨의 말줄임 등).
//
// 결과는 다음 layout 까지 살아 있습니다. 실패하면 결과를 비웁니다. 한 객체를 여러 스레드가 함께 쓰지 않습니다(글꼴은 읽기만 하므로 함께 써도 됩니다).

#include "yr_font.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace yr {

    enum class TextDirection : uint8_t {
        /// 글자는 왼쪽에서 오른쪽, 줄은 위에서 아래.
        HORIZONTAL,
        /// 글자는 위에서 아래, 줄은 오른쪽에서 왼쪽.
        VERTICAL,
    };

    /// 상자를 넘칠 때(위 "넘침").
    enum class TextOverflow : uint8_t { NONE, CLIP, ELLIPSIS, SHRINK };

    enum class TextHorizontalAlign : uint8_t { LEFT, CENTER, RIGHT };
    enum class TextVerticalAlign : uint8_t { TOP, MIDDLE, BOTTOM };

    struct TextLayoutOptions {
        /// 순서 있는 글꼴 목록(대체 사슬). 하나 이상, 모두 만들어진 글꼴이어야 합니다. 배치하는 동안만 봅니다.
        const Font* const* fonts = nullptr;
        uint32_t fontCount = 0;
        /// 어느 굽기로 그릴지와 1 em 의 픽셀 수. 위 "크기"를 보십시오.
        FontStrikeMode mode = FontStrikeMode::BITMAP;
        float size = 16.0f;
        TextDirection direction = TextDirection::HORIZONTAL;
        /// 상자(픽셀). 줄 방향의 축(가로면 width, 세로면 height)은 줄 길이 제한이기도 합니다. 0 이면 제한 없음·내용 크기.
        float width = 0.0f;
        float height = 0.0f;
        TextHorizontalAlign horizontalAlign = TextHorizontalAlign::LEFT;
        TextVerticalAlign verticalAlign = TextVerticalAlign::TOP;
        /// 첫 글꼴 줄 높이의 배수.
        float lineSpacing = 1.0f;
        /// 글자 크기(size)에 대한 비율. 음수면 좁힙니다.
        float letterSpacing = 0.0f;
        /// 커닝 표를 쓸지.
        bool kerning = true;
        /// 줄 방향 상자에서 줄을 바꿀지. 끄면 '\n' 에서만.
        bool wrap = true;
        TextOverflow overflow = TextOverflow::NONE;
        /// SHRINK 만: 가장 작은 크기(0 < minSize <= size).
        float minSize = 0.0f;
        /// SHRINK 만: 최소 크기에서도 넘칠 때(NONE·CLIP·ELLIPSIS).
        TextOverflow shrinkFallback = TextOverflow::ELLIPSIS;
        /// 글자 경계의 펜 자리(TextLayout::carets)를 모을지. 입력칸의 캐럿·선택·클릭 자리에 씁니다. 끄면 비용이 없습니다.
        bool collectCarets = false;
    };

    /// 그릴 글리프 사각형 하나. 그릴 것이 없는 글리프(공백 등)는 내지 않습니다.
    struct GlyphQuad {
        /// 화면 사각형(픽셀, 상자 왼쪽 위 기준, y 아래).
        float x, y, width, height;
        /// 페이지 텍스처 좌표(0~1). rotated 가 거짓이면 (u0,v0) = 왼쪽 위, (u1,v1) = 오른쪽 아래.
        /// rotated 가 참이면(90° 시계 방향) 화면의 왼쪽 위 = (u0,v1), 오른쪽 위 = (u0,v0), 오른쪽 아래 = (u1,v0), 왼쪽 아래 = (u1,v1).
        float u0, v0, u1, v1;
        /// 글꼴 목록의 번호, 그 글꼴의 페이지 번호(Font::page).
        uint16_t font;
        uint16_t page;
        /// 그 글꼴의 글리프 번호(세로 대체를 거친 것).
        uint32_t glyph;
        /// 이 글리프를 낸 코드 포인트의 문자열 안 바이트 자리. 말줄임표는 그 줄의 textEnd(덜어 낸 자리).
        uint32_t textOffset;
        bool rotated;
    };

    /// 글자 경계 하나의 펜 자리(TextLayoutOptions::collectCarets). 줄마다 그 줄의 글자 앞마다 하나, 그리고 줄 끝(마지막 글자의 전진폭 뒤,
    /// 자간 뺌)에 하나입니다. 빈 줄은 하나. 말줄임으로 덜어 낸 글자에는 없습니다.
    struct TextCaret {
        /// 이 경계 뒤 글자의 바이트 자리(줄 끝은 그 줄 마지막 글자의 끝).
        uint32_t textOffset;
        /// 펜 자리(픽셀, 상자 기준). 가로: 기준선 위, 세로: 열 가운데 선 위. 커닝·자간을 넣은 배치의 값 그대로(비트맵의 반올림 전).
        float x, y;
    };

    /// 한 줄(세로면 한 열).
    struct TextLine {
        /// quads() 안의 범위.
        uint32_t firstQuad, quadCount;
        /// 문자열 안의 바이트 범위 [textBegin, textEnd). 줄 끝의 공백은 들고, 끊은 '\n' 은 들지 않습니다.
        uint32_t textBegin, textEnd;
        /// 펜의 시작점(정렬 뒤). 가로: 기준선 위의 왼쪽 끝. 세로: 열 가운데 선 위의 위 끝.
        float x, y;
        /// 줄 방향의 길이(끝 공백 뺌, 말줄임이면 말줄임표까지).
        float extent;
    };

    /// 배치 부품. 결과 버퍼를 들고 다음 layout 에서 다시 씁니다.
    class TextLayout {
    public:
        enum class Result {
            OK,
            /// 글꼴 목록이 비었거나 만들어지지 않은 글꼴, 문자열 nullptr(크기 > 0), 크기·상자·간격이 유한하지 않거나 범위 밖,
            /// 열거형 값이 엉뚱함(shrinkFallback 에 SHRINK 포함), SHRINK 인데 minSize 가 (0, size] 밖,
            /// 세로인데 첫 글꼴에 세로 표가 없음, 글꼴 수 > 65536.
            INVALID_ARGUMENT,
            /// 쓰인 글꼴에 요청한 굽기가 없음(비트맵이면 그 크기, SDF 면 SDF 굽기).
            NO_STRIKE,
        };

        /// 배치합니다. 실패하면 알리고 결과를 비웁니다.
        Result layout(const char* text, size_t size, const TextLayoutOptions& options);

        const std::vector<GlyphQuad>& quads() const noexcept { return quads_; }
        /// 줄은 늘 하나 이상입니다(빈 문자열도 빈 줄 하나).
        const std::vector<TextLine>& lines() const noexcept { return lines_; }
        /// collectCarets 일 때만 찹니다(줄 차례, 줄 안은 글자 차례).
        const std::vector<TextCaret>& carets() const noexcept { return carets_; }
        /// 내용의 자리와 크기(정렬 뒤, 펜 기준: 가로 = 줄 길이 × (ascent − descent 부터 마지막 줄까지), 세로는 축을 바꿔).
        float contentX() const noexcept { return contentX_; }
        float contentY() const noexcept { return contentY_; }
        float contentWidth() const noexcept { return contentWidth_; }
        float contentHeight() const noexcept { return contentHeight_; }
        /// 글꼴 목록의 i 번 글꼴에 쓴 굽기 번호. 쓰지 않았으면 FONT_NO_STRIKE.
        uint32_t strikeOf(uint32_t font) const;
        /// 실제로 배치한 크기(1 em 의 픽셀 수). SHRINK 가 아니면 size 그대로.
        float layoutSize() const noexcept { return layoutSize_; }
        /// 마지막 크기에서 상자를 넘쳤는지(자르기·말줄임을 하기 전 기준).
        bool overflowed() const noexcept { return overflowed_; }

    private:
        /// 코드 포인트 하나를 잰 것(배치 안에서만 씀).
        struct Item {
            uint32_t glyph;
            uint32_t textOffset, textEnd;
            /// 줄 방향 전진폭(em 단위 = 크기 1 픽셀일 때, 커닝·자간 뺌). 줄이기가 크기만 바꿔 다시 잴 수 있게.
            float advance;
            uint16_t font;
            /// 줄바꿈 갈래(cpp 의 ItemKind).
            uint8_t kind;
            bool rotated;
        };
        std::vector<Item> items_;
        std::vector<GlyphQuad> quads_;
        std::vector<TextLine> lines_;
        std::vector<TextCaret> carets_;
        std::vector<uint32_t> strikes_;
        float contentX_ = 0.0f, contentY_ = 0.0f, contentWidth_ = 0.0f, contentHeight_ = 0.0f;
        float layoutSize_ = 0.0f;
        bool overflowed_ = false;
    };
}

#endif
