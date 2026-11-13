#ifndef YR_TOOL_COMMAND_H_
#define YR_TOOL_COMMAND_H_

// 편집 명령과 되돌리기 기록(spec-17 T2, 축 3·P4). 명령은 놓인 장을 바꾸는 사용자 동작 하나이고, 노드는 변하지 않는 번호(맨 위 기록의
// 노드, 범위 0)로 듭니다. 명령은 이미 해 놓은 뒤 기록에 쌓습니다(push). 되돌리기는 revert, 다시 하기는 apply 입니다.
// 명령은 처음부터 직렬화할 수 있는 꼴(toJson — JSON 한 줄, 칸 값은 .yrstage 꼴)이고, 저널 파일은 T6 입니다.
//
//   SetFieldCommand   칸 값 하나의 전·후(노드 참조는 대상 번호, 애셋 칸은 경로 — Stage::setField 가 그 노드를 다시 놓음).
//                     숫자 칸 끌기는 앞 명령에 합칩니다(merge — 기록이 열려 있는 동안, History::seal 까지).
//   SetKeyCommand     열쇠의 전·후.
//   InsertCommand     노드 갈래 넣기(조각 글) 또는 빼기(remove = true). 뺄 때 조각·참조·자리를 적어 되살립니다.
//   MoveCommand       부모·차례 옮기기(전·후 부모 번호와 차례 — 차례는 옮긴 노드를 뺀 아이 차례).
//   ReplaceCommand    갈래 하나를 다른 조각으로 바꾸기(부품 더하기·빼기, embed 경로 바꾸기): 전·후 조각.
//   GroupCommand      명령 여럿 = 되돌리기 한 칸(T3 — 여럿 고른 기즈모 끌기). 하기는 차례대로, 되돌리기는 거꾸로.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../../src/core/yr_stage.h"

namespace yr::tool {

    class StageDoc;

    class Command {
    public:
        virtual ~Command() = default;
        /// 합니다(다시 하기). 실패면 false(장은 그대로이거나 칸 오류만).
        virtual bool apply(StageDoc& doc) = 0;
        /// 되돌립니다.
        virtual bool revert(StageDoc& doc) = 0;
        /// JSON 한 줄(끝 줄바꿈 없음).
        virtual std::string toJson() const = 0;
        /// next 를 이 명령에 합칠 수 있으면 합치고 true(같은 칸의 연이은 값 — 끌기).
        virtual bool merge(const Command&) { return false; }
    };

    class SetFieldCommand final : public Command {
    public:
        /// before·after 는 칸 형식의 값(Stage::getField 꼴). 노드 참조 칸이면 값 대신 대상 번호(0 = 빈 참조)를 씁니다.
        SetFieldCommand(uint64_t node, std::string part, std::string field, StageValue before, StageValue after);
        /// 노드 참조 칸: 전·후 대상의 (범위, 번호)(번호 0 = 빈 참조). 품은 장의 열쇠 있는 안쪽 노드도 가리킬 수 있습니다.
        static std::unique_ptr<SetFieldCommand> reference(uint64_t node, std::string part, std::string field, uint64_t beforeScope, uint64_t before,
                                                          uint64_t afterScope, uint64_t after);
        bool apply(StageDoc& doc) override;
        bool revert(StageDoc& doc) override;
        std::string toJson() const override;
        bool merge(const Command& next) override;

        uint64_t node;
        std::string part, field;
        StageValue before, after;
        /// 노드 참조 칸이면 true(beforeTarget·afterTarget 을 씀).
        bool isReference = false;
        uint64_t beforeScope = 0, beforeTarget = 0, afterScope = 0, afterTarget = 0;
    };

    class SetKeyCommand final : public Command {
    public:
        SetKeyCommand(uint64_t node, std::string before, std::string after);
        bool apply(StageDoc& doc) override;
        bool revert(StageDoc& doc) override;
        std::string toJson() const override;

        uint64_t node;
        std::string before, after;
    };

    class InsertCommand final : public Command {
    public:
        /// 넣기: parent(0 = 맨 위)의 position 번째 아이로 fragment(뿌리 하나, 그 뿌리의 번호가 node).
        static std::unique_ptr<InsertCommand> insert(uint64_t parent, uint32_t position, std::string fragment, uint64_t node);
        /// 빼기: node 의 갈래.
        static std::unique_ptr<InsertCommand> remove(uint64_t node);
        bool apply(StageDoc& doc) override;
        bool revert(StageDoc& doc) override;
        std::string toJson() const override;

        bool removing = false;
        uint64_t node = 0;
        uint64_t parent = 0;
        uint32_t position = 0;
        std::string fragment;
        std::vector<StageLink> links;
    };

    class MoveCommand final : public Command {
    public:
        MoveCommand(uint64_t node, uint64_t fromParent, uint32_t fromPosition, uint64_t toParent, uint32_t toPosition);
        bool apply(StageDoc& doc) override;
        bool revert(StageDoc& doc) override;
        std::string toJson() const override;

        uint64_t node;
        uint64_t fromParent, toParent;
        uint32_t fromPosition, toPosition;
    };

    class ReplaceCommand final : public Command {
    public:
        /// what 은 사람이 읽는 꼬리표(addPart Spin 등, toJson 에 씀).
        ReplaceCommand(uint64_t node, std::string what, std::string before, std::string after);
        bool apply(StageDoc& doc) override;
        bool revert(StageDoc& doc) override;
        std::string toJson() const override;

        uint64_t node;
        std::string what, before, after;
    };

    class GroupCommand final : public Command {
    public:
        /// what 은 사람이 읽는 꼬리표(gizmo move 등, toJson 에 씀).
        explicit GroupCommand(std::string what) : what(std::move(what)) {}
        /// 하나라도 실패하면 거기서 멈추고 false(앞의 것은 한 채 — 장은 칸 오류만, 기록에는 쌓지 않음).
        bool apply(StageDoc& doc) override;
        bool revert(StageDoc& doc) override;
        /// {"cmd":"group","what":…,"commands":[…]}.
        std::string toJson() const override;

        std::string what;
        std::vector<std::unique_ptr<Command>> commands;
    };

    /// 되돌리기 기록(P4): 사용자 동작 하나 = 한 칸. 새 명령이 오면 다시 하기 목록을 버립니다. 길이 상한 없음(메모리 안).
    /// 저장 지점과 지금 자리를 견주어 "저장 뒤 바뀜"을 냅니다(되돌려 저장 지점에 오면 꺼짐).
    class History {
    public:
        /// 이미 한 명령을 쌓습니다. mergeable 이고 기록이 열려 있으면(앞 명령도 합치기 명령, seal 전) 앞 명령에 합칩니다.
        void push(std::unique_ptr<Command> command, bool mergeable = false);
        /// 합치기를 닫습니다(끌기 놓기·Enter·포커스 잃기). 다음 push 는 새 칸.
        void seal() noexcept { open_ = false; }
        bool undo(StageDoc& doc);
        bool redo(StageDoc& doc);
        bool canUndo() const noexcept { return at_ > 0; }
        bool canRedo() const noexcept { return at_ < list_.size(); }
        size_t size() const noexcept { return list_.size(); }
        size_t position() const noexcept { return at_; }
        const Command* at(size_t i) const { return i < list_.size() ? list_[i].get() : nullptr; }
        void markSaved() noexcept { saved_ = at_; }
        bool dirty() const noexcept { return saved_ != at_; }
        void clear() noexcept;

    private:
        static constexpr size_t LOST = ~size_t(0);
        std::vector<std::unique_ptr<Command>> list_;
        size_t at_ = 0;
        /// 저장 지점(다시 하기 목록과 함께 버려졌으면 LOST — 다시 저장할 때까지 바뀜).
        size_t saved_ = 0;
        bool open_ = false;
    };
}

#endif // YR_TOOL_COMMAND_H_
