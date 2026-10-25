#include "yr_gfx_pass.h"

namespace yr {

    // PassGraph·ComputeGraph 의 execute 와 RenderPass·ComputePass 의 멤버는 링크된 백엔드의 번역 단위가 정의합니다.

    PassGraph::PassGraph(RenderPass p, PassRecorder* r) : pass(std::move(p)), recorder(r) {}

    PassGraph::~PassGraph() = default;

    void PassGraph::setPass(RenderPass p) {
        YR_GFX_TICK_ONLY();
        pass = std::move(p);
    }

    ComputeGraph::ComputeGraph(ComputeRecorder* r) : recorder(r) {}

    ComputeGraph::~ComputeGraph() = default;
}
