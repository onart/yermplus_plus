#ifndef YR_UI_XML_H_
#define YR_UI_XML_H_

// UI 의 XML 부분집합 파서(spec-08 축 3). 마크업(ui::Document)·스타일(ui::StyleSheet)·아틀라스 구획(ui::Atlas)이 함께 씁니다.
//
//   ui::XmlTree tree;
//   uint32_t line = 0;
//   if(tree.parse(text, size, &line) != ui::XmlTree::Result::OK) { ... }   // line 은 실패한 줄(1 부터)
//   for(uint32_t c = tree.node(0).firstChild; c != ui::XmlTree::NONE; c = tree.node(c).nextSibling) { ... }
//
// 받는 것: 요소, 속성(작은따옴표·큰따옴표), 글, 주석(<!-- -->), 맨 앞의 <?xml ...?> 선언, 맨 앞의 UTF-8 BOM,
//          미리 정한 엔티티(&lt; &gt; &amp; &quot; &apos;)와 문자 참조(&#10; &#x41;).
// 받지 않는 것(SYNTAX): DTD(<!DOCTYPE), CDATA, 선언 밖의 처리 명령, 엔티티 정의. 이름공간은 해석하지 않습니다(이름에 ':' 가 들어가도 그냥 이름).
//
// 요소의 글(Node::text)은 그 요소 바로 아래 글 조각을 이어 붙이고 앞뒤 공백(공백·탭·CR·LF)을 깎은 것입니다. 가운데 공백은 그대로입니다.
// 속성 값은 엔티티만 풀고 공백은 그대로입니다. 한 요소에 같은 이름의 속성이 둘이면 DUPLICATE_ATTRIBUTE 입니다.
// 노드 0 이 최상위 요소이고, 노드 번호는 문서 순서(여는 태그 순서)입니다.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include "../core/yr_array.h"

namespace yr::ui {

    class XmlTree {
    public:
        static constexpr uint32_t NONE = UINT32_MAX;

        enum class Result : uint32_t {
            OK,
            /// 최상위 요소가 없음(빈 문서, 주석뿐).
            EMPTY,
            /// 문법에 맞지 않음(받지 않는 구문 포함).
            SYNTAX,
            /// 태그·주석·요소가 닫히지 않은 채 끝남.
            UNCLOSED,
            /// 닫는 태그의 이름이 여는 태그와 다름.
            MISMATCH,
            /// 모르는 엔티티이거나 문자 참조가 잘못됨(0, 서로게이트, U+10FFFF 초과).
            ENTITY,
            /// 한 요소에 같은 이름의 속성이 둘.
            DUPLICATE_ATTRIBUTE,
            /// 최상위 요소 뒤에 주석·공백 말고 다른 것이 있음.
            TRAILING,
        };

        /// 저장소 안의 문자열 자리. str() 로 읽습니다.
        struct Str {
            uint32_t offset = 0;
            uint32_t size = 0;
        };
        struct Attribute {
            Str name;
            Str value;
        };
        struct Node {
            Str name;
            Str text;
            /// attributes() 안의 범위.
            uint32_t firstAttribute = 0;
            uint32_t attributeCount = 0;
            uint32_t parent = NONE;
            uint32_t firstChild = NONE;
            uint32_t nextSibling = NONE;
            /// 여는 태그가 시작한 줄(1 부터).
            uint32_t line = 0;
        };

        /// 읽습니다. 실패하면 트리를 비우고, errorLine 이 있으면 실패한 줄(1 부터)을 넣습니다.
        Result parse(const char* text, size_t size, uint32_t* errorLine);

        uint32_t nodeCount() const noexcept { return uint32_t(nodes_.size()); }
        const Node& node(uint32_t i) const noexcept { return nodes_[i]; }
        const Attribute& attribute(uint32_t i) const noexcept { return attributes_[i]; }
        std::string_view str(Str s) const noexcept { return std::string_view(pool_.data() + s.offset, s.size); }
        /// 요소 i 의 속성 name 의 값. 없으면 found 가 false(빈 값과 가림).
        std::string_view attributeValue(uint32_t i, std::string_view name, bool* found) const;

    private:
        Array<Node> nodes_;
        Array<Attribute> attributes_;
        std::string pool_;
    };
}

#endif // YR_UI_XML_H_
