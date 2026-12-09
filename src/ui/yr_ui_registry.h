#ifndef YR_UI_REGISTRY_H_
#define YR_UI_REGISTRY_H_

// 성분 종류 표(spec-08 축 10, spec-08a P5): 마크업의 요소 이름 → 성분 객체를 만드는 함수.
//
//   ui::Registry mine = ui::Registry::builtin();       // 기초 성분 아홉이 든 것을 복사해
//   mine.add("gauge", [] { return UniquePtr<ui::Element>(new Gauge()); });   // 사용자 성분을 더함(같은 이름이면 바꿈)
//   root.build(doc, mine);                            // 루트가 살아 있는 동안 mine 도 살아 있어야 합니다(addChild 가 씀)
//
// 기초 성분도 같은 길로 들어 있습니다: panel·text·image·button·check·slider·progress·scroll·dropdown(+ option — 드롭다운의 항목)·input,
// 툴 바탕 성분(spec-17 T1) split·tabs·tree·number·viewport, 여러 줄 편집기(spec-48 ME) textarea.
// 표에 없는 이름은 아무것도 하지 않는 성분(ui::Element)이 됩니다(마크업의 ui 요소도 그렇습니다).

#include "../core/yr_unique_ptr.h"
#include "../core/yr_string.h"
#include <utility>
#include "../core/yr_array.h"
#include "../core/yr_pair.h"

namespace yr::ui {

    class Element;

    class Registry {
    public:
        /// 새 성분 하나를 만듭니다(트리에 넣는 것은 루트 몫).
        using Factory = UniquePtr<Element>(*)();

        /// 기초 성분 아홉(과 option)이 든 표. 읽기만 합니다.
        static const Registry& builtin();

        /// 이름의 함수를 둡니다(있으면 바꿈). factory 가 nullptr 이면 그 이름을 뺍니다.
        void add(StringView type, Factory factory);
        /// 이름의 성분을 만듭니다. 없는 이름이면 ui::Element.
        UniquePtr<Element> create(StringView type) const;
        bool has(StringView type) const;

    private:
        DeepCopyArray<Pair<DeepCopyString, Factory>> entries_;
    };
}

#endif // YR_UI_REGISTRY_H_
