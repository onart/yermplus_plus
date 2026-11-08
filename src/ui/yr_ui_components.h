#ifndef YR_UI_COMPONENTS_H_
#define YR_UI_COMPONENTS_H_

// 기초 성분 아홉(spec-08 축 10, spec-08a P5). ui::Registry::builtin() 에 든 이름으로 마크업에 씁니다. 사용자 성분과 같은 길입니다
// (Element 를 이어 만들고 onPropertiesResolved·measureContent·drawContent·onEvent 를 씀).
//
// 상태 클래스: 성분이 스스로 붙이고 떼어 스타일이 모양을 정합니다 — hover(포인터가 위에), pressed(누르는 중), checked(체크),
//   open(드롭다운이 펼침). 루트가 붙이는 focused·disabled 는 yr_ui_element.h.
// 값 속성(checked·value·selected·scroll-y)은 처음 값과, 그 속성 글이 바뀔 때(setProperty·스타일)만 따릅니다. 사용자 조작·set* 로
//   바뀐 값은 다른 속성 때문에 다시 풀려도 그대로입니다. 사용자 조작으로 바뀌면 CHANGE(Event::value)를 냅니다. set* 는 내지 않습니다.
// 끈 성분(enabled="false")은 누름·끌기·방향 이동·휠에 반응하지 않습니다.
//
// panel     배경·그림만(ui::Element 와 같음).
// text      글자. 글은 text 속성이 있으면 그것, 없으면 요소의 글. "@키" 는 문서의 문자열 표, "@@" 는 "@"(StringTable::resolve).
//   font            글꼴 경로들(공백으로 나눔 — 앞에서부터 대체 사슬). 물려받음.
//   font-size       UI 단위(기본 16). 그리는 크기 = font-size × 루트 배율. 물려받음.
//   font-mode       sdf(기본 — 배율대로) / bitmap(그리는 크기에 가장 가까운, 첫 글꼴의 구운 비트맵 크기 — 같으면 큰 쪽). 물려받음.
//   text-color      "#.."(기본 흰색). 물려받음.
//   text-align      left(기본) / center / right.   text-valign  top(기본) / center / bottom.
//   wrap            true(기본) / false.   overflow  none(기본) / clip / ellipsis / shrink.   min-font-size  shrink 의 가장 작은 크기.
//   line-spacing    줄 높이 배수(기본 1).   letter-spacing  글자 크기에 대한 비율(기본 0).
//   writing         horizontal(기본) / vertical.
//   내용 크기(fit)는 배치한 글의 크기이고, 글은 내용 상자(사각형 − padding)에 정렬합니다.
// image     그림(image 속성). 내용 크기는 구획의 크기(텍셀 하나 = UI 단위 하나).
// button    text 처럼 글을 그리고 눌림을 받습니다. 누른 뒤 안에서 떼거나, 포커스 중 CONFIRM 이면 CLICK. 독점을 빼앗기면(POINTER_CANCEL)
//           CLICK 을 내지 않습니다. 누름·움직임·뗌은 먹지 않고 올려 보냅니다(바깥 스크롤이 끌기를 보게).
// check     button 처럼 눌리고, 누르면 checked 가 뒤집혀 CHANGE(0·1). 체크 표는 checked 일 때 내용 상자에 mark-color·mark-image.
//   checked  true / false(기본).
// slider    가로 슬라이더. 누르고 끌거나 포커스 중 LEFT·RIGHT(step, step 이 0 이면 범위의 1/10)로 값을 바꿈 → CHANGE. 누름·끌기는 먹음.
//   min·max·value·step  기본 0·1·0·0(0 이면 이어짐).
//   fill-color·fill-image  내용 상자 왼쪽부터 손잡이 가운데까지.   thumb-color·thumb-image·thumb-width  손잡이(너비 기본 = 내용 상자 높이).
// progress  진행 막대. min·max·value, fill-color·fill-image(내용 상자 왼쪽부터 값만큼).
// scroll    세로 스크롤 목록. 자식(행)을 세로로 쌓고(layout 은 늘 column, gap 은 씀) 늘 자릅니다. 스크롤은 자식을 그리기 전용으로 옮겨 다시
//           놓지 않습니다. 클립 밖의 행 갈래는 건너뜁니다(행은 자기 사각형 밖에 그리지 않는다고 봄). 휠(wheel-step), 끌기(누른 뒤
//           drag-threshold 넘게 세로로 움직이면 그 포인터의 독점을 가져옴), 방향 이동(포커스가 안에 있으면 UP·DOWN 은 다음 행의 포커스
//           후보로 옮기며 보이게 당김)으로 움직이고 CHANGE(위치). 내용·보기 크기는 마지막 update 의 놓기 기준입니다.
//   scroll-y  위치(UI 단위, 기본 0).   wheel-step  눈금 하나(기본 40).   drag-threshold  기본 8.
// dropdown  button 처럼 고른 항목의 글을 보이고, 누르면 펼칩니다: 자식으로 목록(panel, 클래스 dropdown-list, 세로 쌓기, 너비 fill)을
//           만들고 그 안에 항목마다 button(클래스 dropdown-item, 고른 것은 selected 도, focusable)을 둔 뒤 층(아래 막기)으로 올리고 고른
//           항목에 포커스를 둡니다. 항목을 누르면 고르고(CHANGE, 번호) 닫고, 바깥을 누르거나 CANCEL 이면 닫습니다. 닫으면 포커스는 드롭다운.
//           항목은 마크업의 option 자식들의 요소 글(@키 풀림)이거나 setOptions 의 것입니다.
//   selected  고른 번호(기본 0).
// option    드롭다운의 항목 글. 보이지 않습니다.
// input     한 줄 입력칸(P6, ui::TextField). text 처럼 글꼴·크기·색 속성을 쓰되 늘 한 줄(wrap·overflow·text-align·writing 은 보지 않음 —
//           왼쪽 정렬, 가로)이고, 넘치면 캐럿이 보이게 가로로 밉니다(내용 상자 밖 글자는 잘라 냄). 너비가 fit 이면 글 길이를 따릅니다.
//           포커스를 받으려면 focusable="true" 가 필요합니다(다른 성분과 같음). 포커스 중: 문자(TEXT)는 캐럿 자리에(선택은 바꿈), 조합 중 글
//           (COMPOSE)은 캐럿 자리에 밑줄로 보이고(확정되면 TEXT 로 들어옴), 포커스를 잃으면 보이던 조합 글을 확정으로 넣습니다.
//           키: 왼쪽·오른쪽(Shift 면 선택 넓힘)·Home·End·Backspace·Delete·Ctrl(또는 Super)+A·C·X·V, Enter·숫자판 Enter 는 SUBMIT. 위·아래는
//           먹지 않아 방향 이동이 됩니다. 누르면 그 자리로 캐럿(Shift 면 선택), 끌면 선택. 글이 사용자 조작으로 바뀌면 CHANGE(value 없음 —
//           TextField::text 로 읽음). 소프트 키보드·조합 취소·캐럿 자리·클립보드는 ui::Input 이 창에 잇습니다(yr_ui_input.h).
//   text             처음 글(값 속성 — 처음과 속성 글이 바뀔 때만 따름, "@키" 풂). 사용자 글에는 '@' 풀기를 하지 않습니다.
//   caret-color      기본 = text-color.   selection-color  기본 "#3366CC80".

#include <string>
#include <string_view>
#include <vector>

#include "../font/yr_text_layout.h"
#include "yr_ui_element.h"

namespace yr {
    class Font;
}

namespace yr::ui {

    class Panel : public Element {};

    class Text : public Element {
    public:
        /// text 속성을 둡니다(setProperty("text", ...) 와 같음 — "@키" 도 풂).
        void setText(std::string_view text);
        /// 보이는 글(풀린 것).
        std::string_view shownText() const noexcept { return shown_; }

    protected:
        void onPropertiesResolved() override;
        void measureContent(float availWidth, float availHeight, float* width, float* height) override;
        void drawContent(DrawList* list) const override;
        /// "@키"·"@@" 를 문서의 문자열 표로 풉니다(표가 없으면 "@@" 만).
        std::string_view resolveText(std::string_view text) const;
        /// 픽셀 상자(0 이면 내용 크기)에 배치합니다. 지난번과 같으면 다시 하지 않습니다. 실패하면 false(결과는 빔).
        bool layoutText(float boxWidth, float boxHeight) const;
        /// 속성과 상관없이 이 글을 보입니다(다시 풀지 않고 다시 잼 — 드롭다운이 고른 항목에 씀). 빈 값도 글입니다.
        void setShownOverride(std::string_view text);


    protected:
        // 입력칸(TextField)이 같은 글꼴·배치를 씁니다.
        static constexpr uint32_t MAX_FONTS = 8;
        const Font* fonts_[MAX_FONTS] = {};
        uint32_t fontCount_ = 0;
        bool sdf_ = true;
        uint32_t color_ = 0xFFFFFFFFu;
        TextLayoutOptions options_;
        mutable TextLayout layout_;

    private:
        std::string_view shown_;
        std::string override_;
        bool hasOverride_ = false;
        float fontSize_ = 16;
        mutable bool cached_ = false, cachedOk_ = false;
        mutable float cachedWidth_ = 0, cachedHeight_ = 0, cachedSize_ = 0;
    };

    class Image : public Element {
    protected:
        void measureContent(float availWidth, float availHeight, float* width, float* height) override;
    };

    class Button : public Text {
    protected:
        bool onEvent(const Event& event) override;
        /// 눌렸을 때(기본: CLICK 을 냄).
        virtual void click();
        /// 이 이벤트의 target 이 이 성분이거나 층을 거치지 않은 하위인지.
        bool owns(const Event& event) const;

    private:
        bool pressing_ = false;
        int64_t pointer_ = 0;
    };

    class Check : public Button {
    public:
        bool checked() const noexcept { return checked_; }
        void setChecked(bool checked);

    protected:
        void onPropertiesResolved() override;
        void drawContent(DrawList* list) const override;
        void click() override;

    private:
        bool checked_ = false;
        std::string checkedText_;   // 마지막으로 따른 checked 속성 글
        uint32_t markColor_ = 0;
        bool hasMarkColor_ = false;
        const Atlas* markAtlas_ = nullptr;
        const Atlas::Region* markRegion_ = nullptr;
    };

    class Slider : public Element {
    public:
        float value() const noexcept { return value_; }
        /// 범위로 자르고 step 에 맞춥니다.
        void setValue(float value);

    protected:
        void onPropertiesResolved() override;
        void drawContent(DrawList* list) const override;
        bool onEvent(const Event& event) override;

    private:
        float min_ = 0, max_ = 1, step_ = 0, value_ = 0;
        std::string valueText_;
        float thumbWidth_ = -1;   // UI 단위, 음수면 내용 상자 높이
        uint32_t fillColor_ = 0, thumbColor_ = 0;
        bool hasFillColor_ = false, hasThumbColor_ = false;
        const Atlas* fillAtlas_ = nullptr;
        const Atlas::Region* fillRegion_ = nullptr;
        const Atlas* thumbAtlas_ = nullptr;
        const Atlas::Region* thumbRegion_ = nullptr;
        bool dragging_ = false;
        int64_t pointer_ = 0;
    };

    class Progress : public Element {
    public:
        float value() const noexcept { return value_; }
        void setValue(float value);

    protected:
        void onPropertiesResolved() override;
        void drawContent(DrawList* list) const override;

    private:
        float min_ = 0, max_ = 1, value_ = 0;
        std::string valueText_;
        uint32_t fillColor_ = 0;
        bool hasFillColor_ = false;
        const Atlas* fillAtlas_ = nullptr;
        const Atlas::Region* fillRegion_ = nullptr;
    };

    class ScrollList : public Element {
    public:
        /// 위치(UI 단위). 0 ~ 가장 큰 위치로 자릅니다(마지막 update 의 놓기 기준).
        float scroll() const noexcept { return scroll_; }
        void setScroll(float y);
        /// 가장 큰 위치(내용 높이 − 보기 높이, 0 이상).
        float maxScroll() const;

    protected:
        void onPropertiesResolved() override;
        bool onEvent(const Event& event) override;

    private:
        float scroll_ = 0;
        std::string scrollText_;
        float wheelStep_ = 40, dragThreshold_ = 8;
        bool tracking_ = false, dragging_ = false, stealing_ = false;
        int64_t pointer_ = 0;
        float startY_ = 0, startScroll_ = 0;
    };

    class Dropdown : public Button {
    public:
        uint32_t selected() const noexcept { return selected_; }
        /// 범위 밖이면 그대로.
        void setSelected(uint32_t index);
        /// 항목을 코드로 둡니다(마크업의 option 대신). 펼쳐 있으면 닫습니다.
        void setOptions(const std::vector<std::string>& options);
        const std::vector<std::string>& options() const noexcept { return options_; }
        bool isOpen() const noexcept { return list_ != nullptr; }
        void open();
        void close();

    protected:
        void onPropertiesResolved() override;
        bool onEvent(const Event& event) override;
        void click() override;

    private:
        std::vector<std::string> options_;
        bool codeOptions_ = false;
        uint32_t selected_ = 0;
        std::string selectedText_;
        Element* list_ = nullptr;
    };

    class Option : public Element {
    protected:
        void onPropertiesResolved() override;
    };

    class Input;

    class TextField : public Text {
        friend class Input;
    public:
        /// 지금 글(UTF-8, 조합 중 글은 뺌). 요소의 글(Element::text)을 가립니다.
        std::string_view text() const noexcept { return value_; }
        /// 캐럿 사각형(대상 좌표 픽셀, 성분의 변환 전 — 조합 중이면 조합 안 커서 자리). update 뒤에 맞습니다.
        Rect caretRect() const;

    protected:
        void onPropertiesResolved() override;
        void drawContent(DrawList* list) const override;
        bool onEvent(const Event& event) override;

    private:
        /// 선택을 지우고 캐럿 자리에 넣음(사용자 조작). 바뀌었으면 true.
        bool replaceSelection(const char32_t* chars, size_t count);
        /// 보이는 글(확정 + 캐럿 자리의 조합)을 다시 만들고 배치를 더럽힘.
        void rebuild();
        /// 배치(한 줄)하고 밀기를 캐럿이 보이게 맞춤. 내용 상자 왼쪽 위(x, y)와 너비를 냄. 배치 실패면 false.
        bool place(float* x, float* y, float* width) const;
        /// 보이는 글의 코드 포인트 경계 i 의 펜 x(배치 기준, place 뒤).
        float caretX(uint32_t i) const;
        /// 붙이기(ui::Input 이 클립보드 글을 받아 부름).
        void pasteText(std::string_view textu8);

        std::vector<char32_t> chars_;     // 확정 글
        std::string value_;               // chars_ 의 UTF-8
        std::string valueText_;           // 마지막으로 따른 text 속성 글
        bool followed_ = false;           // text 속성을 한 번이라도 따랐는지
        uint32_t caret_ = 0, anchor_ = 0; // 코드 포인트 번호(선택 = 둘 사이)
        std::vector<char32_t> comp_;      // 조합 중 글(캐럿 자리에 보임)
        uint32_t compCursor_ = 0;
        bool shift_ = false, ctrl_ = false, pressing_ = false;
        int64_t pointer_ = 0;
        uint32_t caretColor_ = 0xFFFFFFFFu, selectionColor_ = 0x80CC6633u;
        bool hasCaretColor_ = false;
        mutable float scroll_ = 0;        // 가로 밀기(픽셀)
        // ui::Input 이 창에 잇는 것
        std::string clipboardOut_;
        bool hasClipboardOut_ = false, pasteWanted_ = false;
    };
}

#endif // YR_UI_COMPONENTS_H_
