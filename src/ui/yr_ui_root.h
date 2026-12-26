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
//   바깥 클립 밖인 갈래는 통째로 건너뜁니다(단순한 컬링). 층으로 올린 갈래(아래 "층")는 바닥 트리 뒤에 층 차례로 그립니다.
//   변환(회전·배율·offset·클립)은 그리기와 적중이 함께 쓰며, 바뀐 뒤 처음 그리기·입력 때 다시 셉니다.
//
// 입력(P4, spec-08 축 7): 윗단이 대상 좌표(setTarget 과 같은 좌표계)로 포인터·키·문자·방향 이동을 먹입니다. 창 입력은 ui::Input
//   (yr_ui_input.h)이 루트들에 나눠 줍니다. 입력 전에 update 를 부르십시오(놓인 사각형 기준).
//   - 적중(레이캐스트): 맞은 것 가운데 맨 위에 그려진 것 — 위 층부터, 한 층 안에서는 트리 순서로 뒤의 갈래가 위이고 그 안에서 리프로
//     내려갑니다. 성분의 hit(yr_ui_element.h)가 self 이고 변환한 사각형 안이며 클립(그리기와 같은 클립) 안이어야 맞습니다.
//     숨김·투명도 0·배율 0·클립으로 빠진 갈래는 맞지 않습니다.
//   - 전파: 올라가는 이벤트(yr_ui_event.h)는 리프의 핸들러 → onEvent → 부모 …로, 어느 쪽이 true 를 내면 멈춥니다.
//   - 포인터 함수의 반환값("먹음")은 이 루트에 맞은 것이 있었거나 막는 층이 막았는지, 독점 중인 포인터인지입니다(핸들러 반환과 무관).
//     키·문자·방향 이동 함수는 핸들러가 true 를 냈는지(방향은 포커스를 옮겼는지도)입니다. ui::Input 은 높은 층의 루트부터 주고 먹으면 멈춥니다.
//   - 독점: 누른 리프가 뗄 때까지 그 포인터의 움직임·뗌을 받습니다. 호버(들어옴·나감)는 독점 중에도 적중을 따릅니다.
//   - 포커스: 루트마다 하나. 누르면 맞은 리프부터 위로 가장 가까운 focusable 성분이 포커스를 받고, 없으면 포커스가 빠집니다.
//     키·문자·방향 이동은 포커스 성분부터 올라갑니다(포커스가 없으면 먹지 않음 — 단 CANCEL 은 맨 위 층이 있으면 그 성분부터).
//   - 방향 이동: 방향을 아무도 먹지 않으면 포커스를 옮깁니다. 후보는 지금 받을 수 있는 층(막는 층이 있으면 그 층과 위, 없으면 전부)의
//     focusable 성분이고, 변환한 사각형 가운데끼리 견주어 그 방향으로 앞에 있는 것(앞 거리 > 0) 가운데 앞 거리 + 2 × 옆 거리가 가장
//     작은 것입니다(같으면 위 층, 트리 순서 앞). 포커스가 없거나 받을 수 없는 층에 있으면 맨 위 층부터 트리 순서로 첫 후보입니다.
//   - 독점 옮기기: capturePointer 로 누른 포인터의 독점을 다른 성분에 넘기면 옛 성분부터 POINTER_CANCEL 이 올라갑니다(스크롤 끌기).
//   - 층(대상 층 스택): pushLayer 로 성분을 올리면 그 갈래는 바닥 트리(와 앞 층)보다 위로 그리고 먼저 적중합니다. 배치·변환·투명도는
//     트리 자리를 따르고, 조상의 클립은 따르지 않습니다(팝업이 스크롤 목록 밖으로 나오게 — 단 조상이 클립으로 통째 빠지면 층도 빠짐). blockBelow 면 그 층(과 위)에서 맞지 않은
//     포인터는 아래로 가지 않고 먹은 것이 되며, 누름은 그 층 성분에 OUTSIDE_PRESS 로 갑니다. 그 층이 숨어 있으면(조상 포함) 막지 않습니다.
//     층으로 올린 성분은 부모의 크기 재기(내용에 맞춤)와 쌓기 차례에 들지 않습니다(쌓기 안이면 내용 상자 왼쪽 위에 놓임).
//   - 위치 없는 조작(drive·canDrive, spec-66): 단추를 그냥 누르고 값을 바로 정합니다. 조건·이벤트·스위치는 yr_ui_drive.h.
//   - 이벤트 처리 중(핸들러·onEvent 안)에는 build(BUSY 를 냄)와 입력 함수(알리고 false)를 부르지 않습니다. 다른 것(setProperty·
//     setFocus·pushLayer 등)은 됩니다.

#include <cstdint>
#include "../core/yr_unique_ptr.h"
#include "../core/yr_string.h"
#include "../core/yr_array.h"
#include "../core/yr_hash_map.h"

#include "../core/yr_asset_manager.h"
#include "yr_ui_drive.h"
#include "yr_ui_element.h"
#include "yr_ui_registry.h"

namespace yr::ui {

    class Document;
    class DrawList;
    class DriveRecorder;

    class Root {
        friend class Element;
        friend class DrawList;
        friend class Input;
        friend class DriveRecorder;
    public:
        enum class Result : uint32_t {
            OK,
            /// 빈 핸들.
            NO_DOCUMENT,
            /// 이벤트 처리 중(트리를 버릴 수 없음).
            BUSY,
        };

        Root();
        ~Root();

        /// 문서로 성분 트리를 만듭니다(있던 트리는 버림). 문서의 스타일·의존은 애셋 관리자가 묶어 둔 것을 씁니다.
        /// 요소 이름마다 registry 의 성분을 만듭니다. registry 는 루트(의 트리)보다 오래 살아야 합니다(addChild 가 씀).
        Result build(const AssetRef<Document>& document, const Registry& registry = Registry::builtin());
        Result build(const AssetRefMT<Document>& document, const Registry& registry = Registry::builtin());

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
        Element* find(StringView id) const;
        const Document* document() const noexcept { return document_; }

        /// 더러우면 재기 → 놓기. 그리기·입력 전에 부릅니다.
        void update();
        /// 그리기 목록을 채웁니다(update 뒤). 위 "그리기"처럼 바뀐 것이 없으면 그대로 둡니다. 다시 채울 때는 비우고 처음부터입니다.
        void buildDrawList(DrawList* list);

        // ---- 입력(위 "입력") ----
        bool pointerDown(int64_t pointer, vec2 pos);
        bool pointerMove(int64_t pointer, vec2 pos);
        bool pointerUp(int64_t pointer, vec2 pos);
        /// 포인터가 사라짐(터치 끝·다른 루트가 가림). 호버 사슬에 POINTER_LEAVE 를 주고 잊습니다. 독점 중이면 독점도 풉니다(POINTER_UP 없이).
        void pointerLeave(int64_t pointer);
        bool wheel(vec2 pos, vec2 delta);
        /// repeat 는 길게 눌러 생긴 OS 반복(down 도 true).
        bool key(Key key, bool down, bool repeat = false);
        bool text(char32_t codepoint);
        /// 조합 중인 글(length 0 이면 조합 끝)을 포커스 성분부터 올립니다(COMPOSE). 글은 이 호출 동안만 봅니다.
        bool compose(const char32_t* text, uint32_t length, uint32_t cursor);
        bool navigate(Navigation navigation);
        /// 포커스를 둡니다(nullptr 이면 뺌). focusable 이 아니어도 됩니다. 옛 성분에 BLUR, 새 성분에 FOCUS.
        void setFocus(Element* e);
        Element* focus() const noexcept { return focus_; }
        /// 누른 포인터의 독점을 e 로 옮깁니다. 옛 성분부터 POINTER_CANCEL(올라감). 그 포인터가 독점 중이 아니면 false. 이벤트 안에서도 됩니다.
        bool capturePointer(int64_t pointer, Element* e);
        /// 끌기 짐(성분 사이를 건너는 끌어다 놓기): 누른 포인터로 source 가 짐(글자)을 들고 끌기 시작합니다. 독점은 그대로(source 가
        /// 움직임·뗌을 계속 받음)이고, 뗄 때 POINTER_UP 을 독점한 성분에 준 뒤 그 자리에 맞은 성분부터 DROP 을 올립니다(맞은 것이 없거나
        /// 막힌 층이면 놓지 않음). 그 포인터가 독점 중이 아니거나 이미 끄는 중이면 false. 이벤트 안에서도 됩니다.
        bool beginDrag(int64_t pointer, Element* source, StringView payload);
        /// 끄는 중인지와 그 짐·시작한 성분·포인터의 마지막 자리(대상 좌표).
        bool dragging() const noexcept { return dragSource_ != nullptr; }
        Element* dragSource() const noexcept { return dragSource_; }
        StringView dragPayload() const noexcept { return dragPayload_; }
        vec2 dragPos() const noexcept { return dragPos_; }
        /// 끌기를 놓지 않고 그칩니다(DROP 없음).
        void cancelDrag() noexcept;
        /// 마우스(포인터 -1)가 원하는 커서 모양: 독점한 성분, 없으면 맞은 리프의 cursorAt(마지막 자리). 이 루트에 마우스가 없으면 ARROW.
        /// 엔진은 커서를 놓지 않습니다 — 응용이 창 가장자리 등과 합쳐 Window::setCursor 로 놓습니다.
        CursorShape wantedCursor() const;
        /// e(이 루트의 성분, 최상위 아님)의 갈래를 층으로 올립니다. 이미 올라 있으면 알리고 그대로.
        void pushLayer(Element* e, bool blockBelow);
        /// e 의 층을 내립니다(맨 위가 아니어도 그 층만). 없으면 아무 일도 없음.
        void popLayer(Element* e);
        size_t layerCount() const noexcept { return layers_.size(); }

        // ---- 위치 없는 조작(yr_ui_drive.h) ----
        /// 사람이 한 것처럼 성분을 조작하고 이벤트를 냅니다. 이 루트의 층만 봅니다(다른 루트의 모달까지는 ui::Input::drive).
        /// tag 는 이때 나는 이벤트의 Event::driveTag. OK 가 아니면 아무것도 바뀌지 않습니다.
        DriveResult drive(StringView id, const DriveCommand& command, uint32_t tag = 0) { return drive(find(id), command, tag); }
        DriveResult drive(Element* e, const DriveCommand& command, uint32_t tag = 0) { return drive(e, command, tag, true); }
        /// 지금 할 수 있는지와 까닭(drive 와 같은 판정, 아무것도 바꾸지 않음).
        DriveResult canDrive(StringView id, const DriveCommand& command) { return drive(find(id), command, 0, false); }
        DriveResult canDrive(Element* e, const DriveCommand& command) { return drive(e, command, 0, false); }

    private:
        struct StyleRef;
        struct InputScope;
        struct Layer {
            Element* element;
            bool blockBelow;
        };
        /// 포인터 하나의 상태.
        struct PointerState {
            int64_t pointer;
            /// 호버 사슬(맞은 리프 → 위로 최상위까지).
            Array<Element*> hover;
            /// 독점한 성분(없으면 nullptr).
            Element* capture;
            /// 마지막 자리(대상 좌표 — 누름·움직임·뗌).
            vec2 pos{ 0, 0 };
        };
        Root(const Root&) = delete;
        Root& operator=(const Root&) = delete;
        Result build(const Document* document, detail::ErasedRef* owner, const Registry& registry);
        /// e 와 하위의 속성을 다시 풉니다.
        void restyle(Element* e);
        void measure(Element* e, float availWidth, float availHeight);
        void arrange(Element* e, const Rect& box);
        /// e 와 하위를 목록에 넣습니다. parent 는 부모의 놓인 좌표 → 대상 좌표, clip 은 부모의 놓인 좌표 → 클립 0~1(clipped 일 때),
        /// cull 은 클립의 대상 좌표 경계 상자, opacity 는 부모까지 곱한 투명도입니다.
        /// cullSelf 면 e 의 변환한 경계 상자가 cull 밖일 때 e 갈래를 건너뜁니다(부모의 setCullChildren).
        void place(Element* e, const Affine& parent, const Affine& clip, bool clipped, const Rect& cull, float opacity, bool cullSelf);
        /// 변환이 더러우면 다시 셉니다(drawSerial_ 이 올라감).
        void placeIfDirty();
        /// e 와 하위(층으로 올린 갈래는 빼고)를 목록에 넣습니다.
        void draw(Element* e, DrawList* list);
        /// pos 에 맞은 리프. 막는 층이 막았으면 nullptr 과 *blocking 에 그 층 성분.
        Element* hitTest(vec2 pos, int64_t pointer, Element** blocking);
        /// e 의 갈래(층으로 올린 갈래는 빼고)에서 pos 에 맞은 리프.
        Element* hit(Element* e, vec2 pos, int64_t pointer);
        DriveResult drive(Element* e, const DriveCommand& command, uint32_t tag, bool execute);
        /// 이 루트가 아래 루트 below 를 통째로 막는지: 막는 층이 보이거나, 최상위가 hit="self" 로 보이고 대상이 below 의 대상을 다 덮음.
        bool blocks(const Root& below) const;
        /// 올라가는 이벤트를 target 부터 줍니다. 누가 먹으면 true.
        bool dispatch(Element* target, Event ev);
        /// 그 성분에게만.
        void send(Element* e, Event ev);
        /// 포인터의 호버 사슬을 hit 의 사슬로 바꾸며 나감·들어옴을 줍니다.
        void hover(PointerState* state, Element* hit, vec2 pos);
        PointerState* pointerState(int64_t pointer, bool create);
        /// e 갈래를 버립니다. 이벤트 중이면 부모에서 바로 떼어 pendingRemovals_ 가 쥐고(트리·배치에서는 바로 빠짐 — 자식 수가 줄어듦),
        /// 루트 상태에서 빼기와 놓기는 입력 함수가 끝날 때로 미룹니다(부르는 중인 핸들러의 성분이 살아 있게).
        void remove(Element* e);
        /// e 갈래를 지금 버립니다.
        void destroy(Element* e);
        /// e 갈래의 성분을 루트 상태(포커스·독점·호버·끌기·층·id·놓인 뒤 알림)에서 뺍니다. 부모는 건드리지 않습니다.
        void forget(Element* e);
        /// 미룬 버리기를 합니다.
        void flushRemovals();

        UniquePtr<detail::ErasedRef> owner_;
        const Document* document_ = nullptr;
        UniquePtr<Element> top_;
        HashMap<StringView, Element*> ids_;
        /// 스타일 규칙의 색인(선택자의 id > 첫 클래스 > 종류 중 하나를 열쇠로).
        Array<StyleRef> styleRefs_;
        HashMap<StringView, Array<uint32_t>> byId_, byClass_, byType_;
        Rect target_;
        float userScale_ = 1;
        int32_t layer_ = 0;
        bool forceArrange_ = true;
        /// 창 성분(Element::setFloating)이 있었는지 — 없으면 배치가 창을 찾지 않음.
        bool anyFloating_ = false;
        /// 창을 앞으로 가져온 번호(Element::raise 마다 +1).
        uint64_t raiseSerial_ = 0;
        // ---- 그리기 ----
        bool drawDirty_ = true;
        /// buildDrawList 마다 +1(성분의 그리기 상태가 이번 것인지 가림).
        uint64_t drawSerial_ = 0;
        const DrawList* lastList_ = nullptr;
        uint64_t lastListVersion_ = 0;
        /// 변환(그리기·적중 상태)을 다시 셀 것.
        bool placeDirty_ = true;
        // ---- 입력 ----
        Array<Layer> layers_;
        Array<PointerState> pointers_;
        Element* focus_ = nullptr;
        /// 이벤트 처리 깊이와 공개 입력 함수 깊이(InputScope).
        uint32_t dispatching_ = 0;
        uint32_t inputDepth_ = 0;
        /// 지금 나는 이벤트에 다는 출처와 번호(drive 하는 동안 DRIVE).
        EventSource source_ = EventSource::USER;
        uint32_t driveTag_ = 0;
        /// 붙은 녹화기(yr_ui_drive_record.h).
        DriveRecorder* recorder_ = nullptr;
        /// 이벤트 중에 부모에서 뗀 갈래(flushRemovals 가 루트 상태에서 빼고 놓음).
        Array<UniquePtr<Element>> pendingRemovals_;
        /// 이번 놓기에서 사각형이 바뀐 성분 중 setArrangeNotify 를 켠 것(update 끝에 onArranged).
        Array<Element*> arranged_;
        /// key 로 본 수식키: 1 왼 Shift, 2 오른 Shift, 4 왼 Control, 8 오른 Control.
        uint8_t modifiers_ = 0;
        /// 끌기 짐(beginDrag). 시작한 성분이 없으면 끄는 중이 아님.
        Element* dragSource_ = nullptr;
        int64_t dragPointer_ = 0;
        String dragPayload_;
        vec2 dragPos_{ 0, 0 };
        const Registry* registry_ = &Registry::builtin();
    };
}

#endif // YR_UI_ROOT_H_
