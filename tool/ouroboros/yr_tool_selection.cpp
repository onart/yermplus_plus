#include "yr_tool_selection.h"

#include "../../src/core/yr_algorithm.h"

namespace yr::tool {

    void Selection::set(const Node& n) {
        nodes_.clear();
        if (n.second) { nodes_.pushBack(n); }
    }

    void Selection::toggle(const Node& n) {
        if (!n.second) { return; }
        const auto it = yr::find(nodes_.begin(), nodes_.end(), n);
        if (it != nodes_.end()) { nodes_.erase(it); }
        else { nodes_.pushBack(n); }
    }

    void Selection::add(const Node& n) {
        if (!n.second) { return; }
        remove(n);
        nodes_.pushBack(n);
    }

    void Selection::remove(const Node& n) {
        nodes_.erase(yr::removeIf(nodes_.begin(), nodes_.end(), [&](const auto& e_) { return e_ == n; }), nodes_.end());
    }

    bool Selection::contains(const Node& n) const { return yr::find(nodes_.begin(), nodes_.end(), n) != nodes_.end(); }

    size_t Selection::prune(const Stage& stage) {
        const size_t before = nodes_.size();
        nodes_.erase(yr::removeIf(nodes_.begin(), nodes_.end(), [&](const Node& n) { return stage.findId(n.first, n.second) == Stage::NONE; }),
                     nodes_.end());
        return before - nodes_.size();
    }

    uint32_t Selection::outer(const Stage& stage, uint32_t node) {
        // 부모 사슬은 칸 번호가 줄어드는 쪽이라(앞 차례) 끝이 있음. 그래도 칸 수만큼만 걷습니다.
        for (uint32_t steps = 0; node != Stage::NONE && node < stage.nodeSlots() && steps <= stage.nodeSlots(); ++steps) {
            const Stage::NodeView v = stage.nodeView(node);
            if (v.editable()) { return node; }
            node = v.parent;
        }
        return Stage::NONE;
    }
}
