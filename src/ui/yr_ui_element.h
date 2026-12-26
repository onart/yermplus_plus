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
//   min-width·min-height·max-width·max-height  크기 한계(UI 단위, 여백은 뺀 자기 사각형). 고정·내용·채움 모두에 듭니다. 최대로 자른 뒤 최소를
//                 지키므로 최소가 최대보다 크면 최소입니다. 내용은 한계 안의 너비로 잽니다(글이 max-width 에서 줄을 바꿈). 쌓기에서 비중으로
//                 나눈 길이가 한계에 걸리면 그 칸을 한계로 굳히고 남는 길이를 나머지 채움이 다시 나눕니다. 최상위 성분과, 자식 크기를 스스로
//                 정하는 성분(split·tabs)의 자식은 한계를 보지 않습니다.
//   anchor        부모 안 기준점(앵커 배치에서만): top-left(기본) top top-right left center right bottom-left bottom bottom-right.
//                 자기 사각형의 같은 점을 부모 내용 상자의 그 점에 맞추고, margin 만큼 안으로 띄웁니다.
//   margin·padding  "모두" / "세로 가로" / "위 오른 아래 왼"(CSS 순서). 기본 0.
//   layout        자식 배치: anchor(기본) / row(가로 쌓기) / column(세로 쌓기)
//   gap           쌓기의 자식 사이 간격. 기본 0.
//   align         쌓기의 교차축 정렬: start(기본) / center / end / stretch(fit 인 자식을 교차축으로 늘림)
//   visible       false 면 배치·그리기에서 빠집니다(크기 0). 기본 true.
// 그리기 전용 값(축 11·Q4 — 바꿔도 다시 재지 않음, 놓기는 변환 전 사각형): rotation(도, 시계 방향), scale(균일 배율), offset "x y"(UI 단위),
//   opacity(0~1). 중심은 사각형 가운데입니다. 속성으로 처음 값을 주고 코드가 set* 로 바꿉니다(다시 풀면 속성 값으로 돌아감).
//   변환은 하위로 물려집니다(자식은 부모의 회전·배율·offset 을 따름). opacity 는 하위로 곱해집니다.
// 그리기 속성(spec-08a P3, 루트의 buildDrawList 가 그림 — 없으면 그리지 않음):
//   background  "#rrggbb" 또는 "#rrggbbaa". 사각형 전체를 그 색으로.
//   radius      배경과 테두리의 모서리 반경(UI 단위): "모두" / "왼쪽위 오른쪽위 오른쪽아래 왼쪽아래". 기본 0. 짧은 변의 반을 넘으면 넷을 같은
//               비율로 줄입니다(큰 값이면 알약 모양). 그림(image)·clip·적중은 사각형 그대로입니다.
//   border-width  테두리 두께(UI 단위, 기본 0 = 없음). 사각형 안쪽에 그리고 배치에는 들지 않습니다(내용을 띄우려면 padding).
//   border-color  "#..". 테두리 색. 없으면 테두리를 그리지 않습니다. 배경이 없어도 그립니다.
//   image       "아틀라스 경로#구획"(yr_ui_atlas.h). 사각형 전체에 늘입니다. 구획에 9-slice 여백이 있으면 귀퉁이는 늘이지 않고
//               (텍셀 하나 = UI 단위 하나, 사각형이 여백 합보다 작으면 여백을 같은 비율로 줄임) 변과 가운데만 늘입니다. 배경 위에 그립니다.
//   tint        "#..". 그림에 곱하는 색(기본 흰색).
//   clip        true 면 하위(자기 그림은 아님)를 이 성분의 내용 상자(사각형 − padding)로 자릅니다. 기본 false.
//               돌린 성분은 그 지역 좌표의 사각형으로 자릅니다. 겹친 클립은 바깥 클립을 안쪽 성분의 좌표로 옮긴 축 정렬 경계 상자와
//               겹친 것이라, 서로 다르게 돌린 클립끼리는 바깥 쪽이 넉넉해집니다(같은 각이면 정확).
//   그리기 순서는 트리 순서(자기 배경 → 그림 → 테두리 → 내용(drawContent) → 자식들)입니다. 루트의 층(Root::pushLayer)으로 올린 갈래는 예외로
//   바닥 트리 뒤에 층 차례로 그립니다. 창(window, spec-63)들은 앞으로 가져온 차례로 자기들 자리 안에서만 순서를 바꿉니다(그리기·적중만 —
//   트리 순서와 포커스 이동은 그대로).
// 입력 속성(spec-08a P4, 루트의 "입력"):
//   hit         self(기본 — 사각형 안이면 맞음) / pass(자기는 통과, 하위는 맞음) / none(갈래 통째 통과). 최상위 성분(ui 요소)만 기본이
//               pass 입니다(대상 전체라 self 면 아래 루트가 늘 가려짐 — 배경을 둔 모달은 hit="self" 로).
//   focusable   true 면 포커스·방향 이동 후보이고, 누르면(이 성분이나 하위를) 포커스를 받습니다. 기본 false.
//   enabled     false 면 포커스·방향 이동 후보가 아니고 누름으로 포커스를 받지 않으며, 클래스 disabled 가 붙습니다(스타일이 모양을
//               바꿈). 이벤트는 그대로 오고, 기초 성분(P5)은 끈 동안 반응하지 않습니다. 기본 true.
//   record      false 면 이 성분과 하위의 조작을 녹화(DriveRecorder, spec-66)에 적지 않습니다(비밀번호 칸 등). 기본 true.
//   cursor      이 성분 위의 커서 모양(CSS 이름): arrow(기본)·text·pointer·crosshair·ew-resize·ns-resize·nwse-resize·nesw-resize·move·
//               not-allowed. 하위가 따로 두지 않으면 하위에도 씁니다(CSS 처럼 물려받음). 성분 종류가 cursorAt 으로 바꿀 수 있습니다
//               (input = text, number = ew-resize, split = 방향 따라, 탭 끌기 = move/not-allowed). 엔진은 커서를 놓지 않고
//               Root::wantedCursor 로 알려 주기만 합니다(놓는 것은 응용 — Window::setCursor).
// 상태 클래스(spec-08a P5): 루트가 포커스 성분에 focused 를, 위 enabled 가 disabled 를 붙입니다. 기초 성분은 hover·pressed·checked·
//   open 을 스스로 붙입니다. 클래스가 바뀌면 그 성분 갈래를 다시 풉니다.
// 코드가 만든 성분(addChild): 마크업 속성·글·id 가 없고, 종류·클래스·setProperty 와 스타일로 풉니다.
// 배치는 두 단계입니다: 재기(measure, 자식부터 원하는 크기) → 놓기(arrange, 부모부터 사각형). 바뀐 성분은 위쪽으로 더러움 표시가 번지고,
//   재기는 더럽지 않고 쓸 수 있는 크기가 같으면 지난 값을 씁니다.

#include <cstdint>
#include <limits>
#include "../core/yr_function.h"
#include "../core/yr_unique_ptr.h"
#include "../core/yr_string.h"
#include "../core/yr_array.h"
#include "../core/yr_deque.h"
#include "../core/yr_pair.h"

#include "../math/yr_math.h"
#include "yr_ui_atlas.h"
#include "yr_ui_event.h"

namespace yr::ui {

    class Root;
    class DrawList;
    class Registry;
    struct DriveCommand;
    enum class DriveResult : uint8_t;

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
    /// 크기 한계(UI 단위). 최소가 최대를 이깁니다.
    struct SizeLimit {
        float min = 0, max = std::numeric_limits<float>::infinity();
        float clamp(float v) const noexcept {
            const float cut = v < max ? v : max;
            return cut > min ? cut : min;
        }
    };
    enum class Anchor : uint8_t { TOP_LEFT, TOP, TOP_RIGHT, LEFT, CENTER, RIGHT, BOTTOM_LEFT, BOTTOM, BOTTOM_RIGHT };
    enum class LayoutMode : uint8_t { ANCHOR, ROW, COLUMN };
    enum class Align : uint8_t { START, CENTER, END, STRETCH };
    enum class HitMode : uint8_t { SELF, PASS, NONE };

    /// 2D 아핀 변환: (x, y) → (a x + c y + tx, b x + d y + ty). 기본은 항등.
    struct Affine {
        float a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
        /// this ∘ o (o 를 먼저 적용).
        Affine operator*(const Affine& o) const noexcept {
            return Affine{ a * o.a + c * o.b, b * o.a + d * o.b, a * o.c + c * o.d, b * o.c + d * o.d,
                           a * o.tx + c * o.ty + tx, b * o.tx + d * o.ty + ty };
        }
        vec2 apply(float x, float y) const noexcept { return vec2{ a * x + c * y + tx, b * x + d * y + ty }; }
        /// 역변환. 행렬식이 0 이면 false(out 은 그대로).
        bool inverse(Affine* out) const noexcept {
            const float det = a * d - b * c;
            if (!(det != 0)) { return false; }
            const float i = 1.0f / det;
            *out = Affine{ d * i, -b * i, -c * i, a * i, (c * ty - d * tx) * i, (b * tx - a * ty) * i };
            return true;
        }
    };

    /// 풀린 배치 속성.
    struct Layout {
        SizeSpec width, height;
        /// 속성으로 준 한계. 하나라도 있으면 limited.
        SizeLimit widthLimit, heightLimit;
        bool limited = false;
        Anchor anchor = Anchor::TOP_LEFT;
        Edges margin, padding;
        LayoutMode mode = LayoutMode::ANCHOR;
        float gap = 0;
        Align align = Align::START;
        bool visible = true;
    };

    class Element {
        friend class Root;
        friend class DrawList;
        friend class DriveRecorder;
    public:
        Element();
        virtual ~Element();

        // ---- 구조 ----
        /// 성분 종류(요소 이름).
        StringView type() const noexcept { return type_; }
        /// 없으면 빈 값.
        StringView id() const noexcept { return id_; }
        /// 요소의 글(앞뒤 공백을 깎은 것). @키 풀기는 글자 성분 몫(P5)입니다.
        StringView text() const noexcept { return text_; }
        const Array<StringView>& classes() const noexcept { return classes_; }
        bool hasClass(StringView name) const;
        /// 클래스를 더하거나 빼면 이 성분과 하위의 속성을 다시 풀고 배치를 더럽힙니다.
        void addClass(StringView name);
        void removeClass(StringView name);
        Element* parent() const noexcept { return parent_; }
        size_t childCount() const noexcept { return children_.size(); }
        Element* child(size_t i) const noexcept { return children_[i].get(); }
        Root* root() const noexcept { return root_; }
        /// 코드로 자식을 끝에 더합니다. registry 가 nullptr 이면 루트가 build 에 받은 표. 스타일을 풀고 배치를 더럽힙니다.
        /// 루트에 들지 않은 성분이면 nullptr. 이벤트 안에서도 됩니다.
        Element* addChild(StringView type, const Registry* registry = nullptr);
        /// 자식(과 그 갈래)을 버립니다. 루트의 포커스·독점·호버·층·id 에서도 뺍니다. 자식 목록(childCount·child)과 배치에서는 늘 바로
        /// 빠집니다. 이벤트 처리 중이면 성분은 그 입력 함수가 끝날 때 놓고(루트 상태에서 빼기도 그때), 그때까지는 그리지도 맞지도 않으며
        /// parent() 는 옛 부모를 가리킵니다. 자식이 아니면 false.
        bool removeChild(Element* child);
        /// 이 성분(과 그 갈래)을 같은 루트의 newParent 의 자식 index 자리(넘으면 끝)로 옮깁니다. 같은 부모 안이면 뺀 뒤의 번호입니다.
        /// 갈래를 다시 풀고(물려받는 속성이 바뀜) 옛·새 부모의 배치를 더럽히며, 두 부모에 onChildrenChanged 를 부릅니다. 포커스·독점·호버는
        /// 그대로입니다. 최상위·층으로 올린 성분·버리기로 한 성분이거나, newParent 가 다른 루트·자기·자기 하위·버리기로 한 성분이면 false.
        /// 이벤트 안에서도 됩니다(도킹).
        bool moveTo(Element* newParent, size_t index);

        // ---- 속성 ----
        /// 풀린 속성 값. 없으면 found 가 false(빈 값과 가림). 값은 다음 다시 풀기까지 유효합니다.
        StringView property(StringView name, bool* found) const;
        /// 코드가 속성을 넣습니다(맨 위 우선순위). 이 성분과 하위를 다시 풀고 배치를 더럽힙니다.
        void setProperty(StringView name, StringView value);
        const Layout& layout() const noexcept { return layout_; }
        /// radius 속성(UI 단위: 왼쪽 위, 오른쪽 위, 오른쪽 아래, 왼쪽 아래 — 줄이기 전 값 넷).
        const float* radius() const noexcept { return radius_; }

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
        /// 바꾸면 루트의 그리기 목록을 다시 만듭니다(배치는 그대로).
        void setRotation(float degrees) noexcept;
        void setScale(float s) noexcept;
        void setOffset(vec2 o) noexcept;
        void setOpacity(float a) noexcept;
        /// 그리기 목록을 다시 만들게 합니다(배치와 무관한 그림이 바뀐 성분이 부름 — 글자 색 등).
        void markDrawDirty() noexcept;
        /// 풀린 clip 속성.
        bool clips() const noexcept { return clip_; }
        /// 풀린 image 속성의 구획(없으면 nullptr).
        const Atlas::Region* imageRegion() const noexcept { return imageRegion_; }

        // ---- 입력 ----
        /// 이벤트 핸들러. 받는 성분과 이벤트를 받고, true 면 부모로 올리지 않습니다(올라가는 이벤트만). onEvent 보다 먼저 불립니다.
        using EventHandler = Function<bool(Element& self, const Event& event)>;
        /// 핸들러를 겁니다(빈 값이면 뗌). 이벤트 안에서 바꿔도 됩니다(그 이벤트에는 옛 것이 끝까지 불림).
        void setEventHandler(EventHandler handler);
        /// 풀린 hit·focusable·enabled 속성.
        HitMode hit() const noexcept { return hit_; }
        bool focusable() const noexcept { return focusable_; }
        bool enabled() const noexcept { return enabled_; }
        /// 대상 좌표 pos 에 포인터가 있을 때(이 성분이 맞은 리프이거나 포인터를 독점함) 원하는 커서 모양. 기본은 자기부터 위로 가장 가까운
        /// cursor 속성(없으면 ARROW). 성분 종류가 상태에 따라 바꿉니다.
        virtual CursorShape cursorAt(vec2 pos) const;
        /// 루트의 층 스택에 올라 있는지.
        bool layered() const noexcept { return layered_; }
        /// 대상 좌표 pos 를 이 성분의 놓인 좌표(변환 전 사각형의 좌표)로 옮깁니다. 이번 배치·변환에서 빠진 성분(숨김 등)이거나
        /// 변환이 납작하면 false(local 은 그대로).
        bool toLocal(vec2 pos, vec2* local) const;

    protected:
        /// 내용 상자에 그릴 자기 내용(글자·그림)의 크기(UI 단위). availWidth·availHeight 는 내용 상자로 쓸 수 있는 크기이고
        /// 무한일 수 있습니다(제한 없음). 기본은 0, 0 입니다. 결과가 바뀌는 일이 생기면 markLayoutDirty 를 부르십시오.
        virtual void measureContent(float availWidth, float availHeight, float* width, float* height);
        /// 속성을 (다시) 푼 뒤. 성분 종류가 자기 속성을 읽는 자리입니다.
        virtual void onPropertiesResolved();
        /// 자기 내용(글자 등)을 그립니다. 루트가 배경·그림 뒤, 자식 앞에 부릅니다. list 의 add* 에 *this 를 넘기면 이 성분의 변환·클립·
        /// 투명도로 들어갑니다. 기본은 아무것도 하지 않습니다.
        virtual void drawContent(DrawList* list) const;
        // ---- 자식 위의 겹침(spec-63 DW1 — 스크롤 막대). setOverlay(true) 인 성분만 부릅니다 ----
        /// 자식들을 그린 뒤에 그립니다(쓰는 법은 drawContent 와 같음). 기본은 아무것도 하지 않습니다.
        virtual void drawOverlay(DrawList* list) const;
        /// 놓인 좌표 local 이 겹침 위인지(pointer 는 Event::pointer 와 같음 — 마우스·터치를 가름, 휠은 -1). true 면 그 자리의 포인터는
        /// 자식보다 먼저 이 성분이 받습니다. 기본은 false.
        virtual bool hitOverlay(vec2 local, int64_t pointer) const;
        void setOverlay(bool on) noexcept;
        bool overlay() const noexcept { return overlay_; }
        /// 이벤트를 받습니다(핸들러 뒤). true 면 부모로 올리지 않습니다(올라가는 이벤트만). 성분 종류(P5)가 씁니다. 기본은 false.
        virtual bool onEvent(const Event& event);
        /// 위치 없는 조작(Root::drive, yr_ui_drive.h). 루트가 숨음·막힘·꺼짐을 본 뒤 부릅니다. execute 가 false 면 되는지만 답하고 아무것도
        /// 바꾸지 않습니다(canDrive). true 면 하고, 사람이 했을 때와 같은 이벤트를 emit 으로 냅니다. 기본은 UNSUPPORTED.
        /// 안쪽 성분에 넘기려면 root()->drive·canDrive 를 부르면 됩니다(출처와 번호는 바깥 조작의 것).
        virtual DriveResult onDrive(const DriveCommand& command, bool execute);
        /// 녹화(yr_ui_drive_record.h): 이 성분이 막 내려는 이벤트를 같은 일을 하는 동작으로 바꿔 줍니다(onDrive 의 짝). 기본은 false(적지 않음).
        /// 글을 넣으면 부르는 동안 살아 있어야 합니다.
        virtual bool onRecord(const Event& event, DriveCommand* command) const;
        /// 이 성분이 스스로 만든 부품(id 없는 단추 등)으로 표시합니다 — 녹화가 바깥 성분의 이벤트로 적으므로 못 적은 것으로 세지 않음.
        static void markPart(Element* e) noexcept { e->part_ = true; }
        /// 이 성분부터 올라가는 이벤트를 냅니다(CLICK·CHANGE 등, target 은 이 성분). 누가 먹으면 true. 루트에 들지 않았으면 false.
        bool emit(Event event);
        // ---- 성분 종류가 onPropertiesResolved 안에서 풀린 값을 고치는 자리 ----
        Layout& resolvedLayout() noexcept { return layout_; }
        void setResolvedClip(bool clip) noexcept { clip_ = clip; }
        /// 자식들을 그리기·적중에서 이만큼(UI 단위) 옮깁니다(그리기 전용 — 다시 놓지 않음). 스크롤이 씁니다.
        void setChildOffset(vec2 offset) noexcept;
        vec2 childOffset() const noexcept { return childOffset_; }
        /// true 면 변환한 사각형의 경계 상자가 이 성분의 클립 밖인 자식 갈래를 통째로 건너뜁니다(자식이 자기 사각형 밖에 그리지 않는다고
        /// 봄 — 스크롤 목록의 "보이는 범위만"). clip 이 아닌 성분에서는 뜻이 없습니다.
        void setCullChildren(bool cull) noexcept;
        // ---- 성분 종류가 배치를 맡는 자리(spec-17 T1 — split·tabs·viewport) ----
        /// 자식을 성분이 놓습니다. 루트의 놓기가 이 성분의 내용 상자(content, UI 단위 — 부모 좌표 그대로)를 셈한 뒤 부르고, true 면 루트는
        /// 자식을 놓지 않습니다(그러면 모든 자식을 arrangeChild 로 놓으십시오 — 안 놓은 자식은 지난 사각형에 남음). 기본은 false.
        /// 재기(원하는 크기)는 layout 대로 그대로입니다.
        virtual bool arrangeChildren(const Rect& content);
        /// arrangeChildren 안에서 자식 하나를 box(UI 단위, 여백 뺀 상자)에 놓습니다.
        void arrangeChild(Element* child, const Rect& box);
        /// 자식이 더해지거나(addChild) 버려지거나 moveTo 로 들고 났을 때. 문서로 만드는 build 때는 부르지 않습니다. 기본은 아무것도 안 함.
        /// 이벤트 안에서 불릴 수 있습니다.
        virtual void onChildrenChanged();
        /// 이 성분의 놓기가 돈 뒤(사각형·배율·padding 이 바뀌었을 수 있음 — 견주기는 성분 몫). setArrangeNotify(true) 인 성분만, 루트의 update 끝
        /// (놓기가 다 끝난 뒤)에 부릅니다. 이벤트를 내도 되고, 그 안에서 버린 성분은 update 가 끝나기 전에 치웁니다.
        virtual void onArranged();
        void setArrangeNotify(bool on) noexcept { arrangeNotify_ = on; }
        // ---- 떠 있는 창(spec-63 DW2). onPropertiesResolved 안에서 켭니다 ----
        /// true 면 크기가 부모의 내용 상자를 넘지 않고(최소 크기는 지킴), 이 성분이나 하위를 누르면 창인 형제들 가운데 맨 앞으로 옵니다.
        /// 부모의 내용 상자 크기가 바뀌면 자기 사각형이 같아도 다시 놓습니다(onArranged 가 불림).
        void setFloating(bool on) noexcept;
        /// 창인 형제들 가운데 맨 앞으로(그리기·적중만, 다시 놓지 않음). 창이 아니면 아무것도 안 함.
        void raise() noexcept;
        /// true 면 except 를 뺀 자식을 모두 visible="false" 로 풉니다(자식의 속성은 그대로 — 끄면 되돌아옴). 자식을 다시 풀지는 않으므로
        /// onPropertiesResolved 안이나, 이 성분을 다시 풀기 전에 부르십시오.
        void setChildrenHidden(bool hidden, const Element* except) noexcept {
            childrenHidden_ = hidden;
            shownChild_ = except;
        }

    private:
        /// 자기와 조상이 모두 보이는지(visible·투명도·배율·버림). 배치·클립은 보지 않습니다.
        bool shown() const noexcept;
        struct Property {
            StringView name;
            StringView value;
        };
        Element(const Element&) = delete;
        Element& operator=(const Element&) = delete;

        Root* root_ = nullptr;
        Element* parent_ = nullptr;
        Array<UniquePtr<Element>> children_;
        /// 문서의 노드 번호. 코드가 만든 성분은 NO_NODE.
        static constexpr uint32_t NO_NODE = 0xFFFFFFFFu;
        uint32_t node_ = 0;
        StringView type_, id_, text_;
        /// 코드가 만든 성분의 종류 글(type_ 이 가리킴).
        String ownedType_;
        Array<StringView> classes_;
        /// addClass·setProperty 로 넣은 글(주소가 바뀌지 않게 deque).
        Deque<String, DequeLayout::CHUNKED> ownedClasses_;
        Deque<Pair<String, String>, DequeLayout::CHUNKED> sets_;
        Array<Property> properties_;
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
        // ---- 그리기 속성(풀린 것) ----
        uint32_t background_ = 0;                    // RGBA8(R 이 가장 낮은 바이트)
        bool hasBackground_ = false;
        float radius_[4] = { 0, 0, 0, 0 };           // UI 단위: 왼쪽 위, 오른쪽 위, 오른쪽 아래, 왼쪽 아래
        float borderWidth_ = 0;                      // UI 단위
        uint32_t borderColor_ = 0;                   // RGBA8(알파 0 이면 그리지 않음)
        bool clip_ = false;
        // ---- 입력 속성·상태 ----
        HitMode hit_ = HitMode::SELF;
        CursorShape cursor_ = CursorShape::ARROW;
        bool hasCursor_ = false;   // cursor 속성을 이 성분이 풀었는지(아니면 부모 것을 씀)
        bool focusable_ = false;
        bool enabled_ = true;
        /// 버리기로 함(이벤트 처리가 끝나면 루트가 버림).
        bool removing_ = false;
        bool cullChildren_ = false;
        /// 성분이 스스로 만든 부품(markPart).
        bool part_ = false;
        bool overlay_ = false;
        // ---- 크기 한계·떠 있는 창 ----
        /// 배치에 쓰는 한계(속성의 한계, 창이면 부모의 내용 상자와 겹친 것). limited_ 가 false 면 보지 않습니다.
        SizeLimit limit_[2];
        bool limited_ = false;
        bool floating_ = false;
        /// 자식을 숨김(setChildrenHidden)과 그때도 보이는 자식(견주기만 함).
        bool childrenHidden_ = false;
        const Element* shownChild_ = nullptr;
        /// 자식 가운데 앞으로 가져온 창이 있음(변환 셈이 paintOrder_ 를 채움).
        bool reordered_ = false;
        /// 마지막으로 앞으로 가져온 번호(Root::raiseSerial_, 0 이면 없음).
        uint64_t raise_ = 0;
        /// 그리는 차례의 자식(비었으면 트리 순서).
        Array<Element*> paintOrder_;
        bool arrangeNotify_ = false;
        vec2 childOffset_{ 0, 0 };
        /// 루트의 층 스택에 올라 있음.
        bool layered_ = false;
        EventHandler handler_;
        const Atlas* imageAtlas_ = nullptr;
        const Atlas::Region* imageRegion_ = nullptr;
        uint32_t tint_ = 0xFFFFFFFFu;
        // ---- 그리기·적중 상태(루트의 마지막 변환 셈이 센 것, drawSerial_ 이 루트의 것과 같을 때만 뜻이 있음 — 다르면 빠진 성분) ----
        uint64_t drawSerial_ = 0;
        Affine world_;                               // 놓인 좌표(픽셀) → 대상 좌표
        Affine clipMap_;                             // 놓인 좌표 → 클립 사각형을 0~1 로 편 좌표(hasClipState_ 일 때)
        Rect cull_;                                  // 클립의 대상 좌표 경계 상자(hasClipState_ 일 때)
        float drawOpacity_ = 1;                      // 위에서 곱한 투명도
        bool hasClipState_ = false;
    };
}

#endif // YR_UI_ELEMENT_H_
