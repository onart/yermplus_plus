#ifndef YR_UI_DRAW_LIST_H_
#define YR_UI_DRAW_LIST_H_

// UI 그리기 목록(spec-08a P3, Q1). 루트(Root::buildDrawList)가 트리 순서로 채우고, UI 렌더러(yr_ui_renderer.h)가 윗단 노드의 기록 안에서 그립니다.
//
//   root.update();                       // 재기 → 놓기
//   root.buildDrawList(&list);           // 바뀐 것이 없으면(같은 목록) 지난 것을 그대로 둠
//   ...기록 콜백 안에서...
//   renderer.record(pass, list);
//
// 항목: 사각형 하나 = 인스턴스 하나(널 메시 정점 넷). 텍스처·종류·색·uv·샘플링 묶기와, 성분의 변환을 곱한 화면 평행사변형, 클립 좌표를 듭니다.
//   addRegion 은 구획의 텍셀 반, addGlyphs 는 페이지의 텍셀 반으로 묶습니다.
//   COLOR         텍스처 × 색(텍스처가 없으면 흰색 = 단색 사각형).
//   ROUND_RECT    단색 둥근 사각형(cornerRadius) 또는 그 안쪽 테두리 띠(strokeWidth > 0). 텍스처를 쓰지 않습니다. 경계는 화면 픽셀 한 폭.
//   BITMAP_GLYPH  텍스처 .r 을 덮임으로(글꼴 비트맵 페이지). SDF_GLYPH  .r 을 거리로(경계 값 sdfEdge, 화면 픽셀 한 폭).
// 좌표: 항목 사각형은 성분의 놓인 좌표(Element::rect() 와 같은 대상 픽셀)이고, 성분의 그리기 변환(회전·배율·offset, 위에서 물려받은 것)을
//   곱해 넣습니다. 그 변환·클립·투명도는 루트가 마지막 buildDrawList 에서 그 성분에 센 값입니다. 그때 건너뛴 성분(숨김·투명도 0·
//   배율 0·클립 밖)으로 더하면 아무것도 넣지 않습니다.
// 묶음(축 8 (가)): 같은 텍스처(와 같은 Quad::pma)가 목록 순서로 이어지는 항목은 한 줄(run)이고, 렌더러는 줄 하나를 그리기 한 번으로 그립니다
//   (Renderer::setBatching(false) 면 항목마다 한 번). 목록이 순서를 바꾸거나 다른 텍스처의 항목을 건너 합치지 않습니다.
// 컬링(단순): 클립 아래 항목은 화면 경계 상자가 클립의 경계 상자와 겹치지 않으면 넣지 않습니다. 클립이 없는 항목은 늘 넣습니다.
// GPU 사본: 렌더러가 목록이 바뀐 뒤 처음 기록할 때 인스턴스 메시(목록이 쥠)에 통째로 올립니다.
// 스레드: tick 스레드 전용. 복사하지 않습니다(옮기기는 됨).

#include <cstdint>
#include "../core/yr_array.h"

#include "../core/yr_gfx_resource.h"
#include "yr_ui_element.h"

namespace yr {
    class Font;
    class TextLayout;
}

namespace yr::ui {

    class Root;
    class Renderer;

    enum class ItemKind : uint8_t { COLOR, BITMAP_GLYPH, SDF_GLYPH, ROUND_RECT };

    /// 항목 하나(DrawList::add). 이름이 gfx 의 yr::DrawItem 과 겹치지 않게 Quad 입니다.
    struct Quad {
        /// 성분의 놓인 좌표의 사각형(픽셀).
        Rect rect;
        /// 텍스처 좌표: 왼쪽 위·오른쪽 아래.
        float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
        /// RGBA8(R 이 가장 낮은 바이트). 성분의 투명도를 알파에 곱해 넣습니다.
        uint32_t color = 0xFFFFFFFFu;
        ItemKind kind = ItemKind::COLOR;
        /// SDF_GLYPH 의 경계 값(FontStrike::sdfOnEdge).
        float sdfEdge = 0.5f;
        /// 샘플링을 uv 사각형 안쪽으로 이만큼(uv 단위, 보통 텍셀 반) 줄인 상자로 묶습니다. 늘인 9-slice 조각·아틀라스 구획이
        /// LINEAR 샘플링으로 이웃 텍셀을 섞지 않게 합니다(1:1 로 그린 픽셀은 텍셀 가운데라 그대로). 0 이면 묶지 않음.
        float insetU = 0, insetV = 0;
        /// 돌린 글자(GlyphQuad::rotated 의 uv 대응: 화면 왼쪽 위 = (u0, v1), 오른쪽 위 = (u0, v0)).
        bool rotated = false;
        /// ROUND_RECT 의 모서리 반경(rect 와 같은 단위: 왼쪽 위, 오른쪽 위, 오른쪽 아래, 왼쪽 아래). 짧은 변의 반을 넘으면 넷을 같은 비율로 줄입니다.
        float cornerRadius[4] = { 0, 0, 0, 0 };
        /// ROUND_RECT: 0 이면 속을 채우고, 크면 경계에서 안쪽으로 이만큼의 띠만 그립니다.
        float strokeWidth = 0;
        /// nullptr 이면 흰색(COLOR·ROUND_RECT 만 뜻이 있음). 목록이 핸들을 복사해 쥡니다.
        const Texture* texture = nullptr;
        /// COLOR: 텍스처가 미리 곱한 알파입니다(AlphaBlend::pma 로 그림). color 는 그대로 곱하지 않은 알파로 줍니다. 다른 종류에서는 보지 않습니다.
        bool pma = false;
    };

    class DrawList {
        friend class Root;
        friend class Renderer;
    public:
        /// 같은 텍스처가 이어진 항목들(렌더러의 그리기 한 번).
        struct Run {
            /// 빈 핸들이면 흰색.
            Texture texture;
            uint32_t first, count;
            /// 미리 곱한 알파 그림의 줄(Quad::pma).
            bool pma;
        };

        /// 인스턴스 하나의 바이트 수(셰이더 ui/ui.vert 의 입력과 같은 꼴: vec4 다섯 + RGBA8).
        static constexpr uint32_t INSTANCE_STRIDE = 84;

        DrawList();
        ~DrawList();
        DrawList(DrawList&&) noexcept = default;
        DrawList& operator=(DrawList&&) noexcept = default;
        DrawList(const DrawList&) = delete;
        DrawList& operator=(const DrawList&) = delete;

        void clear();
        /// 성분 e 의 그리기 상태로 항목 하나를 더합니다. 유한하지 않은 값·크기 0 이하는 넣지 않습니다.
        void add(const Element& e, const Quad& quad);
        /// 성분 없이 화면 픽셀 그대로 항목 하나를 더합니다(변환·클립·투명도 없음 — UI 트리 밖, 예: 호스트가 장 보기 텍스처를 창에 깔 때).
        /// 유한하지 않은 값·크기 0 이하는 넣지 않습니다.
        void addScreen(const Quad& quad);
        /// 아틀라스 구획을 사각형에 그립니다. 9-slice 여백이 있으면 조각 아홉(크기 0 인 조각은 뺌)으로, 여백 텍셀 하나가 sliceScale 픽셀입니다.
        /// 사각형이 여백 합보다 작으면 그 축의 여백을 같은 비율로 줄입니다. 아틀라스가 묶이지 않았으면(texture() 가 nullptr) 넣지 않습니다.
        void addRegion(const Element& e, const Rect& rect, const Atlas& atlas, const Atlas::Region& region, float sliceScale, uint32_t color);
        /// 글자 배치 결과(TextLayout, 상자 왼쪽 위가 (x, y))를 넣습니다. fonts 는 배치에 준 목록이고, 글리프마다 그 글꼴 페이지가 텍스처,
        /// 쓴 굽기의 모드가 종류입니다. color 는 모든 글자의 색입니다.
        void addGlyphs(const Element& e, const TextLayout& layout, const Font* const* fonts, uint32_t fontCount, float x, float y, uint32_t color);
        /// 글리프 하나(글리프 번호 glyph, 굽기 strike)를 펜 자리(기준선 위의 점, 성분의 놓인 좌표)에 글자 크기 size(픽셀)로 넣습니다
        /// (spec-48 ME — 고정폭 칸 배치처럼 TextLayout 없이 자리를 세는 성분용). 비트맵 굽기는 굽기 크기 그대로·펜을 정수 픽셀로 맞추고,
        /// SDF 는 size / 굽기 크기로 늘입니다(TextLayout 의 가로 배치와 같은 셈). 범위 밖 번호·그릴 것이 없는 글리프는 넣지 않습니다.
        /// cut 이 있으면 사각형을 그 상자(성분의 놓인 좌표)로 잘라 내고 uv 도 같은 비율로 줄입니다(스크롤하는 편집기의 내용 상자 가장자리).
        void addGlyph(const Element& e, const Font& font, uint32_t strike, uint32_t glyph, float penX, float penY, float size, uint32_t color,
                      const Rect* cut = nullptr);

        /// 항목 수(인스턴스 수)와 줄(같은 텍스처가 이어진 것) 수.
        uint32_t itemCount() const noexcept { return uint32_t(instances_.size() / INSTANCE_STRIDE); }
        uint32_t runCount() const noexcept { return uint32_t(runs_.size()); }
        const Array<Run>& runs() const noexcept { return runs_; }
        /// 인스턴스 바이트(항목마다 INSTANCE_STRIDE, 꼴은 셰이더 ui/ui.vert 의 입력과 yr_ui_draw_list.cpp 의 add).
        const uint8_t* instanceData() const noexcept { return instances_.data(); }
        /// 판 번호. 목록이 바뀔 때마다 새 값이고, 모든 목록에 걸쳐 겹치지 않습니다.
        uint64_t version() const noexcept { return version_; }

    private:
        Array<uint8_t> instances_;
        Array<Run> runs_;
        uint64_t version_;
        // ---- GPU 사본(렌더러가 씀) ----
        mutable Mesh mesh_;
        mutable uint32_t meshCapacity_ = 0;
        mutable uint64_t uploadedVersion_ = 0;
    };
}

#endif // YR_UI_DRAW_LIST_H_
