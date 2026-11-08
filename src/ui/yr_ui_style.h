#ifndef YR_UI_STYLE_H_
#define YR_UI_STYLE_H_

// UI 스타일 애셋(spec-08 축 3, spec-08a P2). 마크업과 같은 XML 부분집합입니다.
//
//   <style>
//     <rule select="button" background="#202020ff" padding="4 8"/>
//     <rule select="button.primary, #ok" background="#3060c0ff"/>
//     <rule select=".title" font="fonts/ui.yrfont" font-size="24"/>
//   </style>
//
// 선택자: 성분 종류(요소 이름)·.클래스·#id 를 이어 붙인 복합 선택자 하나(예: button.primary.big#ok). 쉼표로 여럿.
//   자손·자식 결합자, 의사 클래스, * 는 없습니다. 이름 글자는 ASCII 영숫자와 _ - 입니다.
// 우선순위(축 3): id 수 > 클래스 수 > 종류 수, 같으면 나중 것(같은 스타일 안에서는 뒤 규칙, 스타일 사이에서는 문서가 뒤에 적은 스타일).
//   마크업 속성에 직접 쓴 값이 맨 위입니다. 하위로 물려받는 것은 글자 값(font·font-size·text-color)뿐입니다.
// 속성: rule 의 select 밖의 속성이 모두 속성입니다. 이름과 값은 해석하지 않고 들고 있다가 루트가 성분에 풀어 줍니다(ui::Element).
// 의존: font(공백으로 나눈 글꼴 경로들, FONT)·image(아틀라스 경로#구획, UI_ATLAS) 값의 경로입니다(collectAssetPaths).

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "yr_ui_binding.h"
#include "yr_ui_xml.h"

namespace yr::ui {

    class StyleSheet {
    public:
        enum class Result : uint32_t {
            OK,
            /// XML 로 읽지 못함(줄 번호는 parse 의 line).
            XML,
            /// 최상위 요소가 style 이 아님.
            NOT_STYLE,
            /// style 아래에 rule 이 아닌 요소가 있음.
            NOT_RULE,
            /// rule 에 select 가 없음.
            NO_SELECT,
            /// 선택자를 읽지 못함(빈 선택자, 모르는 글자, id 가 둘).
            BAD_SELECTOR,
        };

        /// 복합 선택자 하나. 이름들은 tree() 의 저장소 안 자리입니다(size 0 이면 없음).
        struct Selector {
            XmlTree::Str type;
            XmlTree::Str id;
            /// classes() 안의 범위.
            uint32_t firstClass = 0;
            uint32_t classCount = 0;
            /// (id 수 << 20) | (클래스 수 << 10) | 종류 수. 클수록 위입니다.
            uint32_t specificity = 0;
        };
        struct Rule {
            /// tree() 의 rule 요소. 속성은 그 요소의 select 밖의 속성입니다.
            uint32_t node = 0;
            /// selectors() 안의 범위.
            uint32_t firstSelector = 0;
            uint32_t selectorCount = 0;
        };

        /// 읽습니다. 실패하면 out 을 비우고 line 이 있으면 실패한 줄을 넣습니다.
        static Result parse(const char* text, size_t size, StyleSheet* out, uint32_t* line);

        /// 이 스타일이 가리키는 의존 애셋(중복 없이, 처음 나온 순서). 애셋 로더의 dependencies 입니다.
        void dependencies(std::vector<AssetId>* out) const;
        /// 속성 하나가 가리키는 애셋 경로를 out 에 더합니다(이미 있으면 더하지 않음). 문서도 이것을 씁니다.
        static void collectAssetPaths(std::string_view name, std::string_view value, std::vector<AssetId>* out);

        const XmlTree& tree() const noexcept { return tree_; }
        const std::vector<Rule>& rules() const noexcept { return rules_; }
        const std::vector<Selector>& selectors() const noexcept { return selectors_; }
        const std::vector<XmlTree::Str>& classes() const noexcept { return classes_; }
        /// 묶인 의존(애셋 관리자가 만든 경우). 직접 parse 만 한 것은 비어 있습니다.
        const AssetBinding& binding() const noexcept { return binding_; }
        AssetBinding& binding() noexcept { return binding_; }

    private:
        XmlTree tree_;
        std::vector<Rule> rules_;
        std::vector<Selector> selectors_;
        std::vector<XmlTree::Str> classes_;
        AssetBinding binding_;
    };
}

#endif // YR_UI_STYLE_H_
