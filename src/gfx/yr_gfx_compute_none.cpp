// 컴퓨트·저장 버퍼를 아직 구현하지 않은 백엔드가 링크하는 빈 정의입니다(yr_gfx_resource.h 의 StorageBuffer·ComputePipeline,
// yr_gfx_pass.h 의 ComputePass·ComputeGraph::execute). 생성은 모두 UNSUPPORTED 로 실패하므로 비어 있지 않은 핸들이 생기지 않고,
// 핸들 멤버 함수는 불릴 일이 없습니다. 컴퓨트 노드는 콜백을 부르지 않습니다.
// 백엔드가 컴퓨트를 구현하면 그 백엔드의 sources.cmake 에서 이 파일을 뺍니다.

#include "../core/yr_gfx.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"

namespace yr {

    namespace {
        template<class H>
        H unsupported() {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
            return H{};
        }
    }

    StorageBuffer Graphics::createStorageBuffer(const StorageBufferCreationOptions&) { return unsupported<StorageBuffer>(); }
    ComputePipeline Graphics::createComputePipeline(const ComputePipelineCreationOptions&) { return unsupported<ComputePipeline>(); }

    // 아래는 비어 있지 않은 핸들·기록 중인 컴퓨트 패스에서만 불리므로 닿지 않습니다.
    void StorageBuffer::disposeValue() { YR_DEBUG_ALERT("unreachable"); }
    bool StorageBuffer::update(const void*, uint32_t, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); return false; }
    bool StorageBuffer::isUploaded() const { YR_DEBUG_ALERT("unreachable"); return false; }

    void ComputePipeline::disposeValue() { YR_DEBUG_ALERT("unreachable"); }

    void ComputeGraph::execute() {}
    void ComputePass::bindPipeline(const ComputePipeline&) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::bindSet(uint32_t, const ShaderResourceSet&, const uint32_t*, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::push(const void*, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::dispatch(uint32_t, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::memoryBarrier() { YR_DEBUG_ALERT("unreachable"); }
}
