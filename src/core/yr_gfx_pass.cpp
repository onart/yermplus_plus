#include "yr_gfx_pass.h"
#include "yr_log.h"

namespace yr {

    // PassGraph·ComputeGraph 의 execute 와 RenderPass·ComputePass 의 멤버는 링크된 백엔드의 번역 단위가 정의합니다.

    PassGraph::PassGraph(RenderPass p, PassRecorder* r) : pass(std::move(p)), recorder(r) {}

    PassGraph::~PassGraph() = default;

    void PassGraph::setPass(RenderPass p) {
        YR_GFX_TICK_ONLY();
        pass = std::move(p);
    }

    void PassGraph::copyColorAfter(uint32_t colorIndex, const CopyTarget& target, uint32_t x, uint32_t y) {
        YR_GFX_TICK_ONLY();
        if(colorIndex >= TargetLayout::MAX_COLOR_TARGETS) { YR_DEBUG_ALERT("PassGraph::copyColorAfter color index out of range:", colorIndex); return; }
        if(!target) { YR_DEBUG_ALERT("PassGraph::copyColorAfter with an empty CopyTarget"); return; }
        copyRequests.push_back({ colorIndex, target, x, y });
    }

    void PassGraph::copyDepthAfter(const CopyTarget& target, uint32_t x, uint32_t y) {
        YR_GFX_TICK_ONLY();
        if(!target) { YR_DEBUG_ALERT("PassGraph::copyDepthAfter with an empty CopyTarget"); return; }
        copyRequests.push_back({ detail::PassCopyRequest::DEPTH, target, x, y });
    }

    ComputeGraph::ComputeGraph(ComputeRecorder* r) : recorder(r) {}

    ComputeGraph::~ComputeGraph() = default;

    TransferGraph::TransferGraph(TransferRecorder* r) : recorder(r) {}

    TransferGraph::~TransferGraph() = default;
}
