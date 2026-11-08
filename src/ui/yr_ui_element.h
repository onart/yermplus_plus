#ifndef YR_UI_ELEMENT_H_
#define YR_UI_ELEMENT_H_

// UI 성분 하나(spec-08 축 4·6·10, spec-08a P2). 루트(ui::Root)가 문서의 요소마다 하나씩 만들어 트리로 듭니다.
//
// 속성: 요소 이름이 성분 종류(type)이고, id·class 는 구조, 그 밖의 마크업 속성과 스타일 규칙의 속성은 모두 "속성"입니다.
//   값은 글자 그대로 들고(property), 아래 배치·그리기 속성만 루트가 풀 때 해석해 둡니다. 성분 종류마다의 속성(P5)은
//   onPropertiesResolved 에서 property 로 읽습니다.
//   우선순위(축 3): setProperty 로 코드가 넣은 값 > 마크업 속성 > 스타일(id > 클래스 > 종류 > 나중 것) > 물려받음(font·font-size·text-color).
//
// 배치 속성(축 4, 길이는 UI 단위 — 화면 픽셀 = UI 단위 × 루트 배율):
//   width·height  수(고정) / fit(내용에 맞춤, 기본) / fill 또는 "fill 비중"(부모를 채움. 쌓기에서는 남는 길이를 비중으로 나눔).
//                 채움은 부모 크기를 정하는 데는 내용 크기로 셉니다: 내용에 맞춘 부모 안의 채움 자식은 부모가 (다른 자식으로) 정한 크기를 채웁니다.
//   anchor        부모 안 기준점(앵커 배치에서만): top-left(기본) top top-right left center right bottom-left bottom bottom-right.
//                 자기 사각형의 같은 점을 부모 내용 상자의 그 점에 맞추고, margin 만큼 안으로 띄웁니다.
//   margin·padding  "모두" / "세로 가로" / "위 오른 아래 왼"(CSS 순서). 기본 0.
//   layout        자식 배치: anchor(기본) / row(가로 쌓기) / column(세로 쌓기)
//   gap           쌓기의 자식 사이 간격. 기본 0.
//   align         쌓기의 교차축 정렬: start(기본) / center / end / stretch(fit 인 자식을 교차축으로 늘림)
//   visible       false 면 배치·그리기에서 빠집니다(크기 0). 기본 true.
// 그리기 전용 값(축 11·Q4 — 바꿔도 다시 재지 않음, 놓기는 변환 전 사각형): rotation(도, 시계 방향), scale(균일 배율), offset "x y"(UI 단위),
//   opacity(0~1). 중심은 사각형 가운데입니다. 속성으로 처음 값을 주고 코드가 set* 로 바꿉니다(다시 풀면 속성 값으로 돌아감).
// 배치는 두 단계입니다: 재기(measure, 자식부터 원하는 크기) → 놓기(arrange, 부모부터 사각형). 바뀐 성분은 위쪽으로 더러움 표시가 번지고,
//   재기는 더럽지 않고 쓸 수 있는 크기가 같으면 지난 값을 씁니다.

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "../math/yr_math.h"

namespace yr::ui {

    class Root;

    /// 사각형(x, y 는 왼쪽 위, y 는 아래가 +).
    struct Rect {
        float x = 0, y = 0, width = 0, height = 0;
    };
    struct Edges {
        float left = 0, top = 0, right = 0, bottom = 0;
    };
    enum class SizeMode : uint8_t { FIXED, FIT, FILL };
    struct SizeSpec {
        SizeMode mode = SizeMode::FIT;
        /// FIXED 면 길이(UI 단위), FILL 이면 비중(0 보다 큼).
        float value = 0;
    };
    enum class Anchor : uint8_t { TOP_LEFT, TOP, TOP_RIGHT, LEFT, CENTER, RIGHT, BOTTOM_LEFT, BOTTOM, BOTTOM_RIGHT };
    enum class LayoutMode : uint8_t { ANCHOR, ROW, COLUMN };
    enum class Align : uint8_t { START, CENTER, END, STRETCH };

    /// 풀린 배치 속성.
    struct Layout {
        SizeSpec width, height;
        Anchor anchor = Anchor::TOP_LEFT;
        Edges margin, padding;
        LayoutMode mode = LayoutMode::ANCHOR;
        float gap = 0;
        Align align = Align::START;
        bool visible = true;
    };

    class Element {
        friend class Root;
    public:
        Element();
        virtual ~Element();

        // ---- 구조 ----
        /// 성분 종류(요소 이름).
        std::string_view type() const noexcept { return type_; }
        /// 없으면 빈 값.
        std::string_view id() const noexcept { return id_; }
        /// 요소의 글(앞뒤 공백을 깎은 것). @키 풀기는 글자 성분 몫(P5)입니다.
        std::string_view text() const noexcept { return text_; }
        const std::vector<std::string_view>& classes() const noexcept { return classes_; }
        bool hasClass(std::string_view name) const;
        /// 클래스를 더하거나 빼면 이 성분과 하위의 속성을 다시 풀고 배치를 더럽힙니다.
        void addClass(std::string_view name);
        void removeClass(std::string_view name);
        Element* parent() const noexcept { return parent_; }
        size_t childCount() const noexcept { return children_.size(); }
        Element* child(size_t i) const noexcept { return children_[i].get(); }
        Root* root() const noexcept { return root_; }

        // ---- 속성 ----
        /// 풀린 속성 값. 없으면 found 가 false(빈 값과 가림). 값은 다음 다시 풀기까지 유효합니다.
        std::string_view property(std::string_view name, bool* found) const;
        /// 코드가 속성을 넣습니다(맨 위 우선순위). 이 성분과 하위를 다시 풀고 배치를 더럽힙니다.
        void setProperty(std::string_view name, std::string_view value);
        const Layout& layout() const noexcept { return layout_; }

        // ---- 배치 결과 ----
        /// 놓인 사각형(화면 픽셀, 대상 기준이 아니라 대상의 좌표계 — Root::setTarget 의 원점을 더한 것). 루트의 update 뒤에 맞습니다.
        const Rect& rect() const noexcept { return rect_; }
        /// 배치를 다시 하게 합니다(내용 크기가 바뀐 성분이 부름). 위쪽으로 번집니다.
        void markLayoutDirty();

        // ---- 그리기 전용 값 ----
        float rotation() const noexcept { return rotation_; }
        float scale() const noexcept { return scale_; }
        vec2 offset() const noexcept { return offset_; }
        float opacity() const noexcept { return opacity_; }
        void setRotation(float degrees) noexcept { rotation_ = degrees; }
        void setScale(float s) noexcept { scale_ = s; }
        void setOffset(vec2 o) noexcept { offset_ = o; }
        void setOpacity(float a) noexcept { opacity_ = a; }

    protected:
        /// 내용 상자에 그릴 자기 내용(글자·그림)의 크기(UI 단위). availWidth·availHeight 는 내용 상자로 쓸 수 있는 크기이고
        /// 무한일 수 있습니다(제한 없음). 기본은 0, 0 입니다. 결과가 바뀌는 일이 생기면 markLayoutDirty 를 부르십시오.
        virtual void measureContent(float availWidth, float availHeight, float* width, float* height);
        /// 속성을 (다시) 푼 뒤. 성분 종류가 자기 속성을 읽는 자리입니다.
        virtual void onPropertiesResolved();

    private:
        struct Property {
            std::string_view name;
            std::string_view value;
        };
        Element(const Element&) = delete;
        Element& operator=(const Element&) = delete;

        Root* root_ = nullptr;
        Element* parent_ = nullptr;
        std::vector<std::unique_ptr<Element>> children_;
        /// 문서의 노드 번호.
        uint32_t node_ = 0;
        std::string_view type_, id_, text_;
        std::vector<std::string_view> classes_;
        /// addClass·setProperty 로 넣은 글(주소가 바뀌지 않게 deque).
        std::deque<std::string> ownedClasses_;
        std::deque<std::pair<std::string, std::string>> sets_;
        std::vector<Property> properties_;
        Layout layout_;
        float rotation_ = 0, scale_ = 1, opacity_ = 1;
        vec2 offset_{ 0, 0 };
        // ---- 배치 상태(UI 단위) ----
        bool measureDirty_ = true;
        bool arrangeDirty_ = true;
        float availWidth_ = -1, availHeight_ = -1;   // 마지막 재기에 받은 여백 상자 크기
        float desiredWidth_ = 0, desiredHeight_ = 0; // 여백 포함 원하는 크기
        Rect box_{ -1, -1, -1, -1 };                 // 마지막으로 놓인 사각형(여백 뺀 상자)
        Rect rect_;
    };
}

#endif // YR_UI_ELEMENT_H_
