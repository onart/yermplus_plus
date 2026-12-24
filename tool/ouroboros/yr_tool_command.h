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
//   GroupCommand      명령 여럿 = 되돌리기 한 칸(T3 — 여럿 고른 기즈모 끌기, T7 — 외부 명령 묶음). 하기는 차례대로, 되돌리기는 거꾸로.
//
// 읽기(T7, 축 12-2): fromJson 이 toJson 꼴을 그대로 읽습니다(T6 저널도 같은 꼴). 외부 요청은 "전" 값(before·from)을 빼고 보내도 되고,
// 그러면 prepare 가 하기 바로 앞에 지금 값으로 채웁니다(넣기의 뿌리 번호가 없으면 새 번호). 노드 참조 칸의 값은 toJson 꼴("범위/번호"
// 16진, 빈 글자 = 빈 참조) 또는 "@장 안 경로"(prepare 가 번호로 바꿈)입니다. touches 는 명령이 바꾸는 노드 번호(바뀜 범위 — P5)입니다.
// 얕은 외부 명령(앱 요청 E19 — 작은 모델이 깊은 조각 JSON 을 자주 깨뜨림): addNode {parent?, position?, key?, parts, children?} 는 조각을 만들어
// insert 로, addPart {node, part} 는 prepare 가 지금 갈래에 부품을 더한 replace 로 읽습니다(toJson·저널은 insert·replace 꼴 그대로).

#include <cstdint>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

#include "../../src/core/yr_stage.h"

namespace yr {
    class Json;
}

namespace yr::tool {

    class StageDoc;

    /// 되돌리기 기록 한 칸의 출처(축 12-5): 툴을 쓰는 사람, 따로 돈 CLI(--attach), MCP 에이전트.
    enum class CommandSource : uint8_t { HUMAN, CLI, MCP };

    class Command {
    public:
        virtual ~Command() = default;
        /// 합니다(다시 하기). 실패면 false(장은 그대로이거나 칸 오류만).
        virtual bool apply(StageDoc& doc) = 0;
        /// 되돌립니다.
        virtual bool revert(StageDoc& doc) = 0;
        /// JSON 한 줄(끝 줄바꿈 없음).
        virtual String toJson() const = 0;
        /// next 를 이 명령에 합칠 수 있으면 합치고 true(같은 칸의 연이은 값 — 끌기).
        virtual bool merge(const Command&) { return false; }
        /// 빠진 전 값을 지금 장에서 채웁니다(외부 명령, 하기 바로 앞 — 채운 뒤에는 아무것도 안 함). 못 채우면 false.
        virtual bool prepare(StageDoc&) { return true; }
        /// 바꾸는 노드 번호(맨 위 기록의 노드)를 out 에 더합니다.
        virtual void touches(Array<uint64_t>* out) const = 0;

        /// 거꾸로 하는 명령의 toJson 한 줄(저널의 거꾸로 줄 — T6 P2): 전·후 값을 바꾸고(넣기↔빼기, 옮기기의 전·후 부모·차례),
        /// 묶음은 거꾸로 하는 명령들을 거꾸로 차례로.
        String reverseJson() const;

        /// toJson 한 줄(또는 그 JSON)에서 명령을 만듭니다. 노드 참조 칸은 registry 의 칸 형식으로 가립니다. 틀리면 nullptr 과 error.
        static UniquePtr<Command> fromJson(const String& line, const StageRegistry& registry, String* error);
        static UniquePtr<Command> fromJson(const Json& j, const StageRegistry& registry, String* error);

        /// 마지막 실패 까닭(영어 한 줄 — 외부 요청의 결과 글, 앱 요청 E18). prepare·apply 가 false 를 낼 때 씁니다(묶음은 실패한 명령의 것).
        String why;
        /// 했지만 버려진 것(없는 애셋, 못 푼 "@경로", 부품이 거절한 값)이 있으면 그 글(영어 한 줄 — 외부 요청 결과의 warnings, 앱 요청 E24).
        String warning;

        /// 외부 명령이 준 조각의 부품·칸 이름과 값 꼴을 registry 와 맞춰 봅니다(앱 요청 E24 — 장은 모르는 칸을 알리고 버린 채 놓음).
        /// 안 맞으면 false 와 why. 저널을 다시 할 때는 부르지 않습니다(옛 저널의 모르는 칸 때문에 뒤 줄까지 잃지 않게).
        virtual bool check(const StageRegistry&) { return true; }
    };

    /// 노드의 부품 이름을 ", " 로 이은 글(외부 요청의 실패 답 — 앱 요청 E26). 없는 노드·부품 없는 노드면 빈 글.
    String partNames(StageDoc& doc, uint64_t node);

    class SetFieldCommand final : public Command {
    public:
        /// before·after 는 칸 형식의 값(Stage::getField 꼴). 노드 참조 칸이면 값 대신 대상 번호(0 = 빈 참조)를 씁니다.
        SetFieldCommand(uint64_t node, String part, String field, StageValue before, StageValue after);
        /// 노드 참조 칸: 전·후 대상의 (범위, 번호)(번호 0 = 빈 참조). 품은 장의 열쇠 있는 안쪽 노드도 가리킬 수 있습니다.
        static UniquePtr<SetFieldCommand> reference(uint64_t node, String part, String field, uint64_t beforeScope, uint64_t before,
                                                          uint64_t afterScope, uint64_t after);
        bool apply(StageDoc& doc) override;
        bool revert(StageDoc& doc) override;
        String toJson() const override;
        bool merge(const Command& next) override;
        bool prepare(StageDoc& doc) override;
        void touches(Array<uint64_t>* out) const override { out->pushBack(node); }

        uint64_t node;
        String part, field;
        StageValue before, after;
        /// 노드 참조 칸이면 true(beforeTarget·afterTarget 을 씀).
        bool isReference = false;
        uint64_t beforeScope = 0, beforeTarget = 0, afterScope = 0, afterTarget = 0;
        /// 외부 명령(fromJson): 전 값이 없음(prepare 가 채움), 참조 대상이 장 안 경로(prepare 가 번호로 — afterByPath).
        bool hasBefore = true, afterByPath = false;
        String afterPath;
    };

    class SetKeyCommand final : public Command {
    public:
        SetKeyCommand(uint64_t node, String before, String after);
        bool apply(StageDoc& doc) override;
        bool revert(StageDoc& doc) override;
        String toJson() const override;
        bool prepare(StageDoc& doc) override;
        void touches(Array<uint64_t>* out) const override { out->pushBack(node); }

        uint64_t node;
        String before, after;
        bool hasBefore = true;
    };

    class InsertCommand final : public Command {
    public:
        /// 넣기: parent(0 = 맨 위)의 position 번째 아이로 fragment(뿌리 하나, 그 뿌리의 번호가 node).
        static UniquePtr<InsertCommand> insert(uint64_t parent, uint32_t position, String fragment, uint64_t node);
        /// 빼기: node 의 갈래.
        static UniquePtr<InsertCommand> remove(uint64_t node);
        bool apply(StageDoc& doc) override;
        bool revert(StageDoc& doc) override;
        String toJson() const override;
        /// 넣기: 조각의 뿌리가 하나인지 보고, 번호 없는 노드마다(자식까지) 새 번호를 매겨 조각에 씁니다(node = 뿌리 번호). 빼기는 그대로.
        /// 자식 번호도 조각에 있어야 저널을 다시 할 때 같은 번호가 되어 뒤 명령이 그 노드를 찾습니다(앱 요청 E23).
        bool prepare(StageDoc& doc) override;
        bool check(const StageRegistry& registry) override;
        void touches(Array<uint64_t>* out) const override { out->pushBack(node); }

        bool removing = false;
        uint64_t node = 0;
        uint64_t parent = 0;
        uint32_t position = 0;
        String fragment;
        Array<StageLink> links;
    };

    class MoveCommand final : public Command {
    public:
        MoveCommand(uint64_t node, uint64_t fromParent, uint32_t fromPosition, uint64_t toParent, uint32_t toPosition);
        bool apply(StageDoc& doc) override;
        bool revert(StageDoc& doc) override;
        String toJson() const override;
        bool prepare(StageDoc& doc) override;
        void touches(Array<uint64_t>* out) const override { out->pushBack(node); }

        uint64_t node;
        uint64_t fromParent, toParent;
        uint32_t fromPosition, toPosition;
        bool hasFrom = true;
    };

    class ReplaceCommand final : public Command {
    public:
        /// what 은 사람이 읽는 꼬리표(addPart Spin 등, toJson 에 씀).
        ReplaceCommand(uint64_t node, String what, String before, String after);
        bool apply(StageDoc& doc) override;
        bool revert(StageDoc& doc) override;
        String toJson() const override;
        bool prepare(StageDoc& doc) override;
        void touches(Array<uint64_t>* out) const override { out->pushBack(node); }
        bool check(const StageRegistry& registry) override;

        uint64_t node;
        String what, before, after;
        bool hasBefore = true;
        /// 외부 addPart(앱 요청 E19): 더할 부품 객체(장 파일 꼴 JSON). prepare 가 지금 갈래(before)에 이 부품을 더해 after 를 만듭니다.
        String partToAdd;
    };

    class GroupCommand final : public Command {
    public:
        /// what 은 사람이 읽는 꼬리표(gizmo move 등, toJson 에 씀).
        explicit GroupCommand(String what) : what(std::move(what)) {}
        /// 명령마다 prepare 뒤 하기. 하나라도 실패하면 앞의 것을 거꾸로 되돌리고 false(failedAt = 실패한 차례 — 기록에는 쌓지 않음).
        bool apply(StageDoc& doc) override;
        bool revert(StageDoc& doc) override;
        /// {"cmd":"group","what":…,"commands":[…]}.
        String toJson() const override;
        bool check(const StageRegistry& registry) override;
        void touches(Array<uint64_t>* out) const override {
            for (const UniquePtr<Command>& c : commands) { c->touches(out); }
        }

        String what;
        Array<UniquePtr<Command>> commands;
        size_t failedAt = 0;
    };

    /// 되돌리기 기록(P4): 사용자 동작 하나 = 한 칸.
    /// 저널(T6): 저널 끝이 기록의 어느 자리인지(journaled) 들고, 저장 때 그 뒤의 칸(앞으로 갔으면 그 칸들, 뒤로 갔으면 되돌린 칸의 거꾸로
    /// 줄)을 journalLines 로 냅니다. 저널에 적힌 칸을 버리면(되돌린 뒤 새 명령) 그 거꾸로 줄을 미리 적어 둡니다. 새 명령이 오면 다시 하기 목록을 버립니다. 길이 상한 없음(메모리 안).
    /// 저장 지점과 지금 자리를 견주어 "저장 뒤 바뀜"을 냅니다(되돌려 저장 지점에 오면 꺼짐).
    /// 칸마다 출처(사람·CLI·MCP — 축 12-5)를 들고, 바깥에서 다시 읽은 자리(바뀜 신호 — P5)는 경계로 적습니다(경계 앞 명령은 다시 읽은
    /// 노드에서 실패할 수 있음).
    class History {
    public:
        static constexpr size_t LOST = ~size_t(0);
        /// 이미 한 명령을 쌓습니다. mergeable 이고 기록이 열려 있으면(앞 명령도 합치기 명령, seal 전) 앞 명령에 합칩니다.
        void push(UniquePtr<Command> command, bool mergeable = false, CommandSource source = CommandSource::HUMAN);
        /// 합치기를 닫습니다(끌기 놓기·Enter·포커스 잃기). 다음 push 는 새 칸.
        void seal() noexcept { open_ = false; }
        /// 사람이 묶는 명령(끌기 합치기)이 열려 있음(외부 명령은 닫힐 때까지 기다림 — 12-6).
        bool isOpen() const noexcept { return open_; }
        CommandSource source(size_t i) const { return i < sources_.size() ? sources_[i] : CommandSource::HUMAN; }
        /// 저장 지점(LOST = 버려짐).
        size_t savedPosition() const noexcept { return saved_; }
        /// 지금 자리에 경계를 적습니다(바깥에서 다시 읽음).
        void markBoundary();
        const Array<size_t>& boundaries() const noexcept { return boundaries_; }
        bool undo(StageDoc& doc);
        bool redo(StageDoc& doc);
        bool canUndo() const noexcept { return at_ > 0; }
        bool canRedo() const noexcept { return at_ < list_.size(); }
        size_t size() const noexcept { return list_.size(); }
        size_t position() const noexcept { return at_; }
        const Command* at(size_t i) const { return i < list_.size() ? list_[i].get() : nullptr; }
        void markSaved() noexcept { saved_ = at_; }
        /// 저널 끝 = 지금 자리(저장·정리·다시 하기 뒤).
        void markJournaled() noexcept {
            journaled_ = at_;
            unjournaled_.clear();
        }
        /// 저널 끝에서 지금 자리까지의 줄(toJson 또는 거꾸로 줄 + "from"). 비면 저널과 같음.
        Array<String> journalLines() const;
        bool dirty() const noexcept { return saved_ != at_; }
        void clear() noexcept;

        /// 명령 한 줄에 출처 칸("from")을 붙입니다(저널 줄).
        static String withFrom(String line, CommandSource source);

    private:
        Array<UniquePtr<Command>> list_;
        Array<CommandSource> sources_;
        Array<size_t> boundaries_;
        size_t at_ = 0;
        /// 저장 지점(다시 하기 목록과 함께 버려졌으면 LOST — 다시 저장할 때까지 바뀜).
        size_t saved_ = 0;
        bool open_ = false;
        /// 저널 끝의 자리와, 그 자리 뒤에서 버려진(되돌린 뒤 새 명령) 저널 칸들의 거꾸로 줄(저널에 붙일 차례).
        size_t journaled_ = 0;
        Array<String> unjournaled_;
    };
}

#endif // YR_TOOL_COMMAND_H_
