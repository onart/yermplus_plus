#ifndef YR_TOOL_SELECTION_H_
#define YR_TOOL_SELECTION_H_

// 툴의 선택(spec-17 T3 P3): 트리와 뷰포트가 함께 쓰는 한 상태. 노드는 변하지 않는 번호 (범위, 번호)로 들고(칸 번호는 다시 놓으면
// 바뀜), 마지막에 고른 것이 primary(인스펙터·기즈모 중심)입니다. 선택 바꾸기는 되돌리기 기록에 남지 않는 조작입니다(축 12-2 와 같음 —
// T7 이 같은 함수로 부름).
//   set     하나만 고름(빈 노드면 비움).   toggle  Ctrl+누르기: 있으면 빼고 없으면 더함.   add  Shift+누르기: 더함(이미 있으면 primary 로).
//   outer   품은 장의 안쪽·모델 펼치기 노드를 누르면 고칠 수 있는 바깥 노드(부모 사슬에서 처음으로 editable 인 것)를 고릅니다(P2).
//           Alt+누르기는 바꾸지 않고 안쪽 노드를 그대로(읽기만, T2 P5).

#include <cstdint>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_pair.h"

#include "../../src/core/yr_stage.h"

namespace yr::tool {

    class Selection {
    public:
        using Node = Pair<uint64_t, uint64_t>;

        void clear() noexcept { nodes_.clear(); }
        /// 번호 0 은 빈 노드(set 은 비움, toggle·add 는 무시).
        void set(const Node& n);
        void toggle(const Node& n);
        void add(const Node& n);
        void remove(const Node& n);
        bool contains(const Node& n) const;
        bool empty() const noexcept { return nodes_.empty(); }
        size_t size() const noexcept { return nodes_.size(); }
        /// 고른 차례(마지막이 primary).
        const Array<Node>& nodes() const noexcept { return nodes_; }
        /// 마지막에 고른 것(없으면 (0, 0)).
        Node primary() const noexcept { return nodes_.empty() ? Node{ 0, 0 } : nodes_.back(); }
        /// 장에 없는 노드를 뺍니다(구조를 바꾼 명령·되돌리기 뒤). 뺀 수.
        size_t prune(const Stage& stage);

        /// 칸 node 의 고칠 수 있는 바깥 노드 칸(자기가 editable 이면 자기). 없으면 Stage::NONE.
        static uint32_t outer(const Stage& stage, uint32_t node);

    private:
        Array<Node> nodes_;
    };
}

#endif // YR_TOOL_SELECTION_H_
