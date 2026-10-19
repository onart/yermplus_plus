#include "yr_gfx_pass.h"

namespace yr {

    // PassGraph::execute 와 RenderPass 의 멤버는 링크된 백엔드의 번역 단위가 정의합니다.

    PassGraph::PassGraph(RenderPass p, PassRecorder* r) : pass(std::move(p)), recorder(r) {}

    PassGraph::~PassGraph() = default;

    void PassGraph::setPass(RenderPass p) {
        pass = std::move(p);
    }
}
