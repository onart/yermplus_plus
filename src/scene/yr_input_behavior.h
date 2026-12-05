#ifndef YR_INPUT_BEHAVIOR_H_
#define YR_INPUT_BEHAVIOR_H_

// 입력 ↔ 행동 트리(spec-42 IG-2): 봇이 행동 트리 잎에서 입력을 넣습니다. 입력만 쓰는 쪽에 행동 트리가 끌려오지 않게 따로 둡니다.
// 넣는 창은 주 창(Window::getMainWindow)이고, 넣은 입력은 IG-0 합성 입력 줄을 거쳐 다음 pollEvents 에 실제 입력과 같은 길로 들어갑니다.
// 사람 손을 섞지 않으려면 창의 blockRealInput(true).
//
// 각본 재생 잎(InputScriptLeaf): 녹화·각본(InputRecording)을 타입에 박은 잎입니다. 녹화는 이름공간 범위(정적 저장)여야 합니다.
//   InputRecording jumpScript;                     // 앱이 BT 를 시작하기 전에 InputScriptBuilder 로 짓거나 load
//   struct Jump : InputScriptLeaf<&jumpScript> {};
//   b.leaf<Jump>("jump");
//   - 첫 tick 에서 재생을 짓고 play 합니다(InputReplay::play 처럼 창의 입력 상태를 빈 것으로 덮어쓰고 첫 프레임 몫을 넣음). 그 뒤 tick 마다
//     그 tick 의 dt 만큼 update — 녹화 dt 와 같은 dt 열이면 프레임 나눔까지 같습니다.
//   - 끝(길이)에 닿은 tick 에 SUCCESS(그때 넣은 마지막 몫은 다음 pollEvents 에 들어감). 주 창이 없거나 짓지 못하면 FAILURE(넣은 것 없음).
//   - SUCCESS 가 아닌 결과로 떼이면(중단·실패·엔티티 죽음) 모두 떼기를 넣습니다(누른 채 남지 않게).
//
// 블랙보드 → 입력 묶기(InputBoard): 앱이 자기 잎의 tick 에서 apply 를 부릅니다. 바뀐 것만 넣습니다.
//   board.bindKey(fireSlot, Key::SPACE);           // bool 칸이 true 인 동안 누른 채
//   board.bindButton(aimSlot, MouseButton::RIGHT);
//   board.bindCursor(xSlot, ySlot);                // float 두 칸 → 커서(처음 apply 에 한 번, 그 뒤 바뀔 때)
//   board.bindTap(jumpCount, Key::W);              // int32 칸이 늘면 그 apply 에 한 번 탭(첫 apply 의 값이 기준)
//   board.apply(agent->blackboard());
//   - unbindAll·소멸은 누르고 있던 키·단추를 뗍니다(잎이 떼일 때 잎 멤버로 두면 저절로).

#include <cstdint>

#include "yr_input_replay.h"
#include "../core/yr_behavior.h"
#include "../core/yr_unique_ptr.h"
#include "../platform/yr_input_record.h"

namespace yr {

    /// 녹화·각본 재생 잎. R 은 정적 저장의 InputRecording.
    template<const InputRecording* R>
    struct InputScriptLeaf {
        BehaviorStatus tick(uint64_t dtNs, const Entity&) {
            if (!replay) {
                Window& w = Window::getMainWindow();
                if (!w.isValid()) { return BehaviorStatus::FAILURE; }
                UniquePtr<InputReplay> r = makeUnique<InputReplay>();   // 재생기는 옮길 수 없어 힙에(잎은 Manager 칸에서 옮겨질 수 있음)
                if (r->load(*R, &w) != InputReplay::Result::OK) { return BehaviorStatus::FAILURE; }
                replay = static_cast<UniquePtr<InputReplay>&&>(r);   // 재생을 시작한 잎만 떼일 때 모두 떼기를 넣음
                replay->play();
                return replay->finished() ? BehaviorStatus::SUCCESS : BehaviorStatus::RUNNING;
            }
            replay->update(dtNs);
            return replay->finished() ? BehaviorStatus::SUCCESS : BehaviorStatus::RUNNING;
        }
        void onExit(const Entity&, BehaviorStatus status) {
            if (status != BehaviorStatus::SUCCESS && replay) {
                Window& w = Window::getMainWindow();
                if (w.isValid()) { detail::injectReleaseAll(w); }
            }
        }

    private:
        UniquePtr<InputReplay> replay;
    };

    /// 블랙보드 칸 → 입력 묶기. 이동만. tick 스레드 전용.
    class InputBoard {
    public:
        InputBoard() = default;
        InputBoard(InputBoard&&) noexcept = default;
        InputBoard& operator=(InputBoard&& o) noexcept;
        InputBoard(const InputBoard&) = delete;
        InputBoard& operator=(const InputBoard&) = delete;
        ~InputBoard();

        /// bool 칸이 true 인 동안 key 를 누른 채.
        void bindKey(BlackboardSlot<bool> from, Key key);
        /// bool 칸이 true 인 동안 button 을 누른 채.
        void bindButton(BlackboardSlot<bool> from, MouseButton button);
        /// float 두 칸 → 커서(창 픽셀).
        void bindCursor(BlackboardSlot<float> x, BlackboardSlot<float> y);
        /// int32 칸이 지난 apply 보다 크면 key 를 한 번 탭(같은 프레임 누름 + 뗌).
        void bindTap(BlackboardSlot<int32_t> from, Key key);
        /// 바뀐 것만 주 창에 넣습니다.
        void apply(const Blackboard& board);
        /// 누르고 있던 키·단추를 떼고 묶기를 모두 풉니다.
        void unbindAll();

    private:
        struct Hold { BlackboardSlot<bool> from; Key key; MouseButton button; bool isKey; bool held; };
        struct Cursor { BlackboardSlot<float> x, y; float lastX, lastY; bool seen; };
        struct Tap { BlackboardSlot<int32_t> from; Key key; int32_t last; bool seen; };
        Array<Hold> holds;
        Array<Cursor> cursors;
        Array<Tap> taps;
    };
}

#endif
