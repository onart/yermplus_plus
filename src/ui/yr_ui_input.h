#ifndef YR_UI_INPUT_H_
#define YR_UI_INPUT_H_

// 창 입력을 UI 루트들에 나눠 주기(spec-08 축 5·7, spec-08a P4).
//
//   ui::Input input;
//   input.add(&hud);                    // 루트는 Input 보다 오래 살거나 remove 로 뺍니다
//   input.add(&menu);
//   // 매 프레임: pollEvents 뒤, 루트들의 update 뒤
//   input.feed(window);
//
// 차례: 높은 층(Root::layer)의 루트부터 주고 먹으면(Root 의 입력 함수가 true) 멈춥니다. 같은 층이면 나중에 add 한 루트가 먼저입니다.
// 바꾸는 것(창 좌표 그대로 — 루트의 대상 좌표가 창 픽셀이라고 봄. 렌더 타깃에 건 루트는 윗단이 Root 의 함수를 직접 부름):
//   - 마우스 왼·오른·가운데 단추 = 포인터 -1·-2·-3. 커서가 움직이면 -1 의 움직임(오른·가운데는 눌려 있는 동안만 움직임을 받음).
//     오른·가운데는 뗀 뒤 pointerLeave. 한 프레임에 눌렀다 떼면 누름 → 뗌, 뗐다 누르면 뗌 → 누름.
//   - 터치 = 터치 번호. 누름 → (자리가 바뀌면) 움직임 → 뗌 → pointerLeave. 한 프레임 안에 눌렀다 뗀 터치도 누름 → 뗌으로 줍니다.
//   - 누름을 먹은 루트가 뗄 때까지 그 포인터를 가집니다(다른 루트는 그동안 그 포인터를 받지 않음).
//     포인터를 위 루트가 먹으면 그 아래 루트들에는 pointerLeave 를 줍니다(호버를 걷음).
//   - 휠은 커서 자리로. 키와 문자는 들어온 차례대로(KeyInput::textIndex) key·text 를 주고, 아무도 먹지 않은 누름(반복 뺌) 가운데
//     방향키는 LEFT·RIGHT·UP·DOWN, Enter·숫자판 Enter 는 CONFIRM, Escape·android 뒤로 가기는 CANCEL 로 navigate 를 줍니다.
//     OS 반복은 key 의 repeat 로 줍니다.
//   - 입력칸(P6, 글을 받는 성분 ui::TextInput — TextField): 키·문자 뒤에, 글을 받는 루트(높은 층부터 포커스가 TextInput 인 첫 루트)의 입력칸이 바뀌었으면
//     창에 cancelComposition(옛 입력칸의 조합 버림 — 입력칸이 BLUR 때 보이던 조합을 확정으로 넣음)과 showSoftKeyboard·hideSoftKeyboard 를
//     부릅니다. 그다음 창의 조합 중 글(Window::composingText)이 지난번과 다르면 compose 를 주고, 입력칸이 있으면 setTextCaret(caretRect)
//     와 setTextContext(textContext)를 부릅니다. 입력칸의 복사는 setClipboardText, 붙이기는 requestClipboardText 로 받아 그 뒤 feed 에서 같은 입력칸이 아직 포커스면 넣습니다.

#include <cstdint>
#include "../core/yr_shared_ptr.h"
#include "../core/yr_string.h"
#include "../core/yr_array.h"

#include "../platform/yr_gui.h"
#include "yr_ui_drive.h"

namespace yr::ui {

    class Root;
    class Element;

    class Input {
    public:
        /// 이미 있으면 아무 일도 없음.
        void add(Root* root);
        /// 없으면 아무 일도 없음. 그 루트가 가진 포인터는 잊습니다(루트에 pointerLeave 를 주지 않음).
        void remove(Root* root);
        /// 창의 이번 프레임 입력을 루트들에 줍니다. 입력칸이 있으면 창의 소프트 키보드·조합·캐럿·클립보드도 부릅니다(위).
        void feed(Window& window);
        /// 넣은 루트들에서 찾아 조작합니다(yr_ui_drive.h). Root::drive 와 같되, 위에 있는 루트가 막는 층을 띄웠거나 최상위가 hit="self" 이고
        /// 그 루트의 대상을 다 덮으면 BLOCKED 입니다. id 가 여러 루트에 있으면 위 루트의 것.
        DriveResult drive(StringView id, const DriveCommand& command, uint32_t tag = 0) { return drive(id, nullptr, command, tag, true); }
        DriveResult drive(Element* e, const DriveCommand& command, uint32_t tag = 0) { return drive(StringView(), e, command, tag, true); }
        DriveResult canDrive(StringView id, const DriveCommand& command) { return drive(id, nullptr, command, 0, false); }
        DriveResult canDrive(Element* e, const DriveCommand& command) { return drive(StringView(), e, command, 0, false); }

    private:
        /// e 가 nullptr 이면 id 로 찾음.
        DriveResult drive(StringView id, Element* e, const DriveCommand& command, uint32_t tag, bool execute);
        struct Owner {
            int64_t pointer;
            Root* root;
        };
        Array<Root*> roots_;
        /// 누름을 먹은 루트(뗄 때까지).
        Array<Owner> owners_;
        vec2 cursor_{ 0, 0 };
        bool hasCursor_ = false;
        /// 터치 칸마다 누름을 준 터치 번호(-1 이면 없음)와 마지막 자리.
        int64_t touchIds_[Touch::MAX_TOUCHES] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
        vec2 touchPos_[Touch::MAX_TOUCHES] = {};
        /// 마지막으로 준 조합 중 글.
        Array<char32_t> composing_;
        uint32_t composingCursor_ = 0;
        /// 글을 받던 입력칸과 그 루트(같은지 견주기만 — 입력칸은 루트의 포커스로만 닿음).
        const Element* field_ = nullptr;
        Root* fieldRoot_ = nullptr;
        /// 붙이기 요청 하나(창의 클립보드 콜백이 채움 — Input 이 먼저 사라져도 콜백이 쥐고 있어 안전).
        struct Paste {
            bool ready = false;
            String text;
            Root* root = nullptr;
            const Element* field = nullptr;
        };
        SharedPtrMT<Paste> paste_;
    };
}

#endif // YR_UI_INPUT_H_
