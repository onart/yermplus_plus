#ifndef YR_UI_EVENT_H_
#define YR_UI_EVENT_H_

// UI 입력 이벤트(spec-08 축 7, spec-08a P4). 루트(ui::Root)가 성분의 이벤트 핸들러(Element::setEventHandler)와
// onEvent 에 줍니다. 차례와 전파는 yr_ui_root.h 의 "입력"을 보십시오.

#include <cstdint>
#include "../core/yr_string.h"

#include "../math/yr_math.h"
#include "../platform/yr_gui.h"

namespace yr::ui {

    class Element;

    /// 방향 이동 입력(입력원 중립 — 키보드는 ui::Input 이 방향키·Enter·Escape 를 이것으로 바꿈, 패드는 자리만).
    enum class Navigation : uint8_t { LEFT, RIGHT, UP, DOWN, CONFIRM, CANCEL };

    enum class EventType : uint8_t {
        // ---- 리프(target)에서 부모로 올라가는 것. 핸들러·onEvent 가 true 를 내면 거기서 멈춤 ----
        /// 누름. 누른 성분(target)이 뗄 때까지 그 포인터를 혼자 가집니다.
        POINTER_DOWN,
        /// 뗌. 독점한 성분에게 갑니다(포인터가 그 밖에 있어도).
        POINTER_UP,
        /// 움직임. 독점 중이면 독점한 성분, 아니면 맞은 성분에게.
        POINTER_MOVE,
        /// 휠(delta 는 Window::scroll 과 같은 단위·방향).
        WHEEL,
        /// 키 누름·뗌(포커스 성분에게). 길게 눌러 생긴 OS 반복은 down·repeat 가 참인 KEY 로 옵니다.
        KEY,
        /// 확정 문자(포커스 성분에게).
        TEXT,
        /// 조합 중인 글이 바뀜(포커스 성분에게, OS IME·손조합 — 확정 전). text·length·cursor, 빈 글이면 조합 끝(확정은 TEXT 로 따로 옴).
        COMPOSE,
        /// 방향 이동 입력(포커스 성분에게). 방향은 아무도 먹지 않으면 루트가 포커스를 그 방향으로 옮깁니다.
        NAVIGATE,
        /// 아래를 막은 층의 바깥(막힌 쪽)을 누름. 그 층의 성분(target)에게 갑니다.
        OUTSIDE_PRESS,
        /// 성분이 눌렸음(버튼 등 — 누른 뒤 안에서 뗌, 포커스 중 CONFIRM). 성분이 냅니다(Element::emit).
        CLICK,
        /// 성분의 값이 사용자 조작(이나 Root::drive)으로 바뀜(value 에 새 값). 코드가 set* 로 바꾼 것은 내지 않습니다.
        CHANGE,
        /// 입력칸에서 Enter(손조합·IME 의 마지막 확정 뒤). 성분이 냅니다.
        SUBMIT,
        /// 독점을 빼앗김(Root::capturePointer). 옛 독점 성분부터 올라갑니다(누른 리프의 조상인 버튼이 알게). 이 포인터의 뗌은 오지 않습니다.
        POINTER_CANCEL,
        /// 탭 끌어 놓기로 배치가 바뀜(tabs, yr_ui_components.h). 놓인 쪽 탭 묶음(남아 있으면, 아니면 그 자리의 부모)부터 올라갑니다.
        DOCK,
        /// 뷰포트 칸의 픽셀 크기가 바뀜(size). 그 성분부터 올라갑니다. 루트의 update 끝에 냅니다.
        RESIZE,
        /// 끌기 짐(Root::beginDrag)을 놓음. 놓은 자리에 맞은 성분부터 올라갑니다(dragSource·payload, pos). 트리 보기는 자기 위에 놓인 것을
        /// 받아 value = 놓인 항목(없으면 -1)·place 를 채워 다시 냅니다(target 이 트리).
        DROP,
        /// 바로가기 메뉴 요청(오른 단추로 누름). 트리 보기가 냅니다: 누른 행을 고르고(바뀌면 CHANGE 먼저) value = 그 항목 번호(행 밖이면 -1),
        /// pos = 누른 자리. 메뉴를 띄우는 것은 응용(ContextMenu::open).
        CONTEXT,
        /// 닫기 단추를 누름(window 의 closable). 창이 냅니다. 숨기거나 버리는 것은 응용이 정합니다(안 하면 아무 일 없음).
        CLOSE,
        // ---- 그 성분에게만(올라가지 않음, 반환값은 보지 않음) ----
        /// 포인터가 이 성분(또는 그 하위)에 들어옴. 바깥 성분부터.
        POINTER_ENTER,
        /// 포인터가 이 성분(과 그 하위)에서 나감. 안쪽 성분부터.
        POINTER_LEAVE,
        FOCUS,
        BLUR,
    };

    /// DROP 이 놓인 자리(트리 보기가 채움): 항목 앞·안(마지막 아이로)·뒤. 다른 성분은 NONE.
    enum class DropPlace : uint8_t { NONE, BEFORE, INSIDE, AFTER };

    /// 이벤트를 일으킨 쪽: 사람(합성 입력도) / 이 엔진의 조작 기능(Root::drive, yr_ui_drive.h).
    enum class EventSource : uint8_t { USER, DRIVE };

    struct Event {
        EventType type = EventType::POINTER_MOVE;
        /// 이벤트를 처음 받은 성분(올라가는 이벤트의 리프). 핸들러의 Element& 는 지금 받는 성분입니다.
        Element* target = nullptr;
        /// 포인터 번호(포인터 이벤트): 마우스 왼·오른·가운데 단추 -1·-2·-3(호버는 -1), 터치는 터치 번호(0 이상).
        int64_t pointer = 0;
        /// 대상 좌표(Root::setTarget 의 좌표계, 픽셀). 포인터·휠 이벤트.
        vec2 pos{ 0, 0 };
        /// pos 를 target 의 놓인 좌표(변환 전 사각형의 좌표, 픽셀)로 옮긴 것. 다른 성분의 좌표는 Element::toLocal.
        vec2 local{ 0, 0 };
        /// 휠 양.
        vec2 delta{ 0, 0 };
        Key key = Key::COUNT;
        /// KEY: 누름이면 true.
        bool down = false;
        /// KEY: 길게 눌러 생긴 OS 반복(down 도 true).
        bool repeat = false;
        char32_t codepoint = 0;
        /// COMPOSE: 조합 중인 글(코드 포인트 length 개, 이벤트 동안만 유효)과 그 안의 커서(0~length).
        const char32_t* text = nullptr;
        uint32_t length = 0;
        uint32_t cursor = 0;
        Navigation navigation = Navigation::CONFIRM;
        /// CHANGE 의 새 값(체크는 0·1, 드롭다운은 고른 번호, 스크롤은 위치(UI 단위)).
        float value = 0;
        /// RESIZE 의 새 크기(픽셀).
        vec2 size{ 0, 0 };
        /// 루트가 key 로 본 수식키(Shift·Control, 왼·오른 어느 쪽이든)가 눌려 있는지. 포인터·휠·키 이벤트에 답니다.
        bool shift = false;
        bool control = false;
        /// DROP: 끌기를 시작한 성분과 짐(이벤트 동안만 유효), 트리 보기가 채우는 놓인 자리.
        Element* dragSource = nullptr;
        StringView payload;
        DropPlace place = DropPlace::NONE;
        /// 누가 일으켰는지. 루트가 답니다(성분이 채워도 덮어씀).
        EventSource source = EventSource::USER;
        /// DRIVE: drive 를 부른 쪽이 준 번호(누가 조작했는지 앱이 가름). USER 면 0.
        uint32_t driveTag = 0;
    };
}

#endif // YR_UI_EVENT_H_
