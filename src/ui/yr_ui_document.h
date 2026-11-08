#ifndef YR_UI_DOCUMENT_H_
#define YR_UI_DOCUMENT_H_

// UI 마크업 문서(spec-08 축 3·5, spec-08a P2). 불변 애셋이고, 루트(ui::Root)가 이것으로 성분 트리를 만듭니다.
//
//   <ui reference="1280 720" style="ui/base.uistyle ui/menu.uistyle" strings="text/ko.strings">
//     <panel id="menu" layout="column" gap="8" anchor="center" padding="16">
//       <text class="title">@menu.title</text>
//       <button id="start" width="fill">@menu.start</button>
//     </panel>
//   </ui>
//
// 최상위 요소는 ui 이고, 문서가 스스로 밝히는 값만 둡니다(축 5).
//   reference  기준 해상도 "너비 높이"(UI 단위). 적으면 루트 배율이 창에 맞춤(min(대상 너비/너비, 대상 높이/높이)), 없으면 윗단이 정함.
//   style      스타일 애셋 경로들(공백으로 나눔). 뒤에 적은 스타일의 규칙이 같은 우선순위에서 이깁니다.
//   strings    문자열 표 애셋 경로(@키 로 가리키는 글자).
// 최상위 요소의 나머지 속성은 성분 속성으로 씁니다(최상위 성분의 크기는 늘 대상 크기라 width·height 는 뜻이 없음).
// 그 아래 요소마다 성분 하나입니다. id·class 는 구조이고 나머지 속성은 성분 속성입니다(ui::Element).
// 의존: style·strings 와, 모든 요소의 font·image 값이 가리키는 경로(StyleSheet::collectAssetPaths).
// id 는 문서 안에서 유일해야 합니다. 겹치면 읽을 때 알리고 루트는 앞 것만 찾습니다(축 6).

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "yr_ui_binding.h"
#include "yr_ui_xml.h"

namespace yr {
    class Font;
    class StringTable;
}

namespace yr::ui {

    class StyleSheet;
    class Atlas;

    class Document {
    public:
        enum class Result : uint32_t {
            OK,
            /// XML 로 읽지 못함.
            XML,
            /// 최상위 요소가 ui 가 아님.
            NOT_UI,
            /// reference 가 양수 둘이 아님.
            BAD_REFERENCE,
            /// 묶을 때: 스타일·문자열 표가 묶이지 않음.
            DEPENDENCY,
        };

        /// 읽습니다. 실패하면 out 을 비우고 line 이 있으면 실패한 줄을 넣습니다.
        static Result parse(const char* text, size_t size, Document* out, uint32_t* line);

        /// 의존 애셋(스타일 순서대로 먼저, 그다음 문자열 표, 그다음 요소들의 글꼴·아틀라스. 중복 없음).
        void dependencies(std::vector<AssetId>* out) const;
        /// 의존을 묶은 뒤(binding 이 찼을 때) 스타일·문자열 표를 찾습니다.
        Result attachDependencies();

        const XmlTree& tree() const noexcept { return tree_; }
        /// 기준 해상도. 없으면 0.
        float referenceWidth() const noexcept { return referenceWidth_; }
        float referenceHeight() const noexcept { return referenceHeight_; }
        /// 묶인 스타일(문서에 적은 순서). 묶기 전에는 비어 있습니다.
        const std::vector<const StyleSheet*>& styles() const noexcept { return styles_; }
        /// 묶인 문자열 표. 없거나 묶기 전에는 nullptr.
        const StringTable* strings() const noexcept { return strings_; }
        /// 경로로 글꼴·아틀라스. 문서의 의존을 먼저, 그다음 스타일들의 의존을 봅니다. 없으면 nullptr.
        const Font* font(std::string_view path) const;
        const Atlas* atlas(std::string_view path) const;
        AssetBinding& binding() noexcept { return binding_; }

    private:
        XmlTree tree_;
        float referenceWidth_ = 0;
        float referenceHeight_ = 0;
        std::vector<const StyleSheet*> styles_;
        const StringTable* strings_ = nullptr;
        AssetBinding binding_;
    };
}

#endif // YR_UI_DOCUMENT_H_
