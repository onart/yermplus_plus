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
//   - 휠은 커서 자리로. 키는 이번 프레임의 키 입력 차례대로 key 를 주고, 아무도 먹지 않은 누름 가운데 방향키는 LEFT·RIGHT·UP·DOWN,
//     Enter·숫자판 Enter 는 CONFIRM, Escape·android 뒤로 가기는 CANCEL 로 navigate 를 줍니다. 문자는 text 로.

#include <cstdint>
#include <vector>

#include "../platform/yr_gui.h"

namespace yr::ui {

    class Root;

    class Input {
    public:
        /// 이미 있으면 아무 일도 없음.
        void add(Root* root);
        /// 없으면 아무 일도 없음. 그 루트가 가진 포인터는 잊습니다(루트에 pointerLeave 를 주지 않음).
        void remove(Root* root);
        /// 창의 이번 프레임 입력을 루트들에 줍니다.
        void feed(const Window& window);

    private:
        struct Owner {
            int64_t pointer;
            Root* root;
        };
        std::vector<Root*> roots_;
        /// 누름을 먹은 루트(뗄 때까지).
        std::vector<Owner> owners_;
        vec2 cursor_{ 0, 0 };
        bool hasCursor_ = false;
        /// 터치 칸마다 누름을 준 터치 번호(-1 이면 없음)와 마지막 자리.
        int64_t touchIds_[Touch::MAX_TOUCHES] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
        vec2 touchPos_[Touch::MAX_TOUCHES] = {};
    };
}

#endif // YR_UI_INPUT_H_
