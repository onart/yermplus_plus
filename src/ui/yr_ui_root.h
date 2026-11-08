#ifndef YR_UI_ROOT_H_
#define YR_UI_ROOT_H_

// UI 루트(spec-08 축 5, spec-08a P2): 마크업 문서 하나를 그릴 자리에 건 실행 인스턴스.
//
//   ui::Root menu;
//   menu.build(documentRef);                        // 애셋 관리자가 만든 문서(의존이 묶인 것). 트리는 루트마다 따로
//   menu.setTarget({ 0, 0, 1280, 720 });            // 대상 안의 사각형(픽셀). 대상(창·렌더 타깃)은 그리기·입력 단계(P3·P4)
//   menu.update();                                  // 더러우면 재기 → 놓기
//   ui::Element* start = menu.find("start");        // id 로 찾기(축 6). 루트가 살아 있는 동안 유효
//
// 배율(축 5): 문서에 reference 가 있으면 min(대상 너비 / 기준 너비, 대상 높이 / 기준 높이), 없으면 setScale 의 값(기본 1).
//   엔진이 DPI 를 따로 읽지 않습니다. 놓은 사각형의 모서리는 화면 픽셀에 맞춰 반올림합니다.
// 최상위 성분(문서의 ui 요소)은 늘 대상 사각형 전체입니다(width·height 를 보지 않음).
// 층 순서: 한 대상에 루트 여럿을 겹칠 때 그리기는 낮은 층부터, 입력은 높은 층부터 받습니다(P3·P4 가 씀).
// 루트는 문서 핸들을 쥐어 문서와 그 의존(스타일·글꼴 등)을 살려 둡니다.
// 그리기(P3): update 뒤 buildDrawList 가 트리 순서로 그리기 목록(yr_ui_draw_list.h)을 채웁니다. 배치·속성·그리기 값이 바뀌지 않았고
//   같은 목록을 지난번에 이 루트가 채운 그대로면 손대지 않습니다(CPU 목록 재사용, GPU 는 렌더러가 매 프레임 전체를 그림).
//   변환은 대상 좌표(setTarget 의 원점을 더한 픽셀)에서 셉니다. 숨김·투명도 0·배율 0 인 갈래와, 클립하는 성분의 내용 상자가
//   바깥 클립 밖인 갈래는 통째로 건너뜁니다(단순한 컬링).

#include <cstdint>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../core/yr_asset_manager.h"
#include "yr_ui_element.h"

namespace yr::ui {

    class Document;
    class DrawList;

    class Root {
        friend class Element;
        friend class DrawList;
    public:
        enum class Result : uint32_t {
            OK,
            /// 빈 핸들.
            NO_DOCUMENT,
        };

        Root();
        ~Root();

        /// 문서로 성분 트리를 만듭니다(있던 트리는 버림). 문서의 스타일·의존은 애셋 관리자가 묶어 둔 것을 씁니다.
        Result build(const AssetRef<Document>& document);
        Result build(const AssetRefMT<Document>& document);

        /// 대상 안의 사각형(픽셀). 바뀌면 다시 놓습니다.
        void setTarget(const Rect& pixels);
        const Rect& target() const noexcept { return target_; }
        /// 문서에 reference 가 없을 때의 배율(0 보다 큼).
        void setScale(float scale);
        /// 지금 쓰는 배율.
        float scale() const noexcept;
        void setLayer(int32_t layer) noexcept { layer_ = layer; }
        int32_t layer() const noexcept { return layer_; }

        /// 최상위 성분. build 전에는 nullptr.
        Element* top() const noexcept { return top_.get(); }
        /// id 로 성분. 없으면 nullptr. 문서에서 겹친 id 는 앞 것입니다.
        Element* find(std::string_view id) const;
        const Document* document() const noexcept { return document_; }

        /// 더러우면 재기 → 놓기. 그리기·입력 전에 부릅니다.
        void update();
        /// 그리기 목록을 채웁니다(update 뒤). 위 "그리기"처럼 바뀐 것이 없으면 그대로 둡니다. 다시 채울 때는 비우고 처음부터입니다.
        void buildDrawList(DrawList* list);

    private:
        struct StyleRef;
        Root(const Root&) = delete;
        Root& operator=(const Root&) = delete;
        Result build(const Document* document, detail::ErasedRef* owner);
        /// e 와 하위의 속성을 다시 풉니다.
        void restyle(Element* e);
        void measure(Element* e, float availWidth, float availHeight);
        void arrange(Element* e, const Rect& box);
        /// e 와 하위를 목록에 넣습니다. parent 는 부모의 놓인 좌표 → 대상 좌표, clip 은 부모의 놓인 좌표 → 클립 0~1(clipped 일 때),
        /// cull 은 클립의 대상 좌표 경계 상자, opacity 는 부모까지 곱한 투명도입니다.
        void draw(Element* e, const Affine& parent, const Affine& clip, bool clipped, const Rect& cull, float opacity, DrawList* list);

        std::unique_ptr<detail::ErasedRef> owner_;
        const Document* document_ = nullptr;
        std::unique_ptr<Element> top_;
        std::unordered_map<std::string_view, Element*> ids_;
        /// 스타일 규칙의 색인(선택자의 id > 첫 클래스 > 종류 중 하나를 열쇠로).
        std::vector<StyleRef> styleRefs_;
        std::unordered_map<std::string_view, std::vector<uint32_t>> byId_, byClass_, byType_;
        Rect target_;
        float userScale_ = 1;
        int32_t layer_ = 0;
        bool forceArrange_ = true;
        // ---- 그리기 ----
        bool drawDirty_ = true;
        /// buildDrawList 마다 +1(성분의 그리기 상태가 이번 것인지 가림).
        uint64_t drawSerial_ = 0;
        const DrawList* lastList_ = nullptr;
        uint64_t lastListVersion_ = 0;
    };
}

#endif // YR_UI_ROOT_H_
