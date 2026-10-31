// 컴퓨트가 없는 백엔드(GLES 3.0·WebGL 2)가 링크하는 빈 정의입니다(yr_gfx_resource.h 의 StorageBuffer·ComputePipeline,
// yr_gfx_pass.h 의 ComputePass·ComputeGraph::execute). GLES 3.1 컴퓨트는 범위 밖이라(spec-04j §8) "아직 안 함"이 아니라
// "이 백엔드에는 없음"으로, 컴퓨트가 없는 Vulkan 장치와 같은 원인을 냅니다(사용자 2026-10-25): 저장 버퍼는 RESOURCE_TYPE,
// 컴퓨트 파이프라인은 SHADER_STAGE(저장 텍스처는 각 백엔드의 createTexture 가 FORMAT_STORAGE 로 거름).
// 생성이 모두 실패하므로 비어 있지 않은 핸들이 생기지 않고, 핸들 멤버 함수는 불릴 일이 없습니다. 컴퓨트 노드는 콜백을 부르지 않습니다.

#include "../core/yr_gfx.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"

namespace yr {

    StorageBuffer Graphics::createStorageBuffer(const StorageBufferCreationOptions&) {
        detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::RESOURCE_TYPE);
        return {};
    }

    ComputePipeline Graphics::createComputePipeline(const ComputePipelineCreationOptions&) {
        detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::SHADER_STAGE);
        return {};
    }

    // 아래는 비어 있지 않은 핸들·기록 중인 컴퓨트 패스에서만 불리므로 닿지 않습니다.
    void StorageBuffer::disposeValue() { YR_DEBUG_ALERT("unreachable"); }
    bool StorageBuffer::update(const void*, uint32_t, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); return false; }
    bool StorageBuffer::updateRange(const void*, uint32_t, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); return false; }
    bool StorageBuffer::isUploaded() const { YR_DEBUG_ALERT("unreachable"); return false; }

    void ComputePipeline::disposeValue() { YR_DEBUG_ALERT("unreachable"); }

    void ComputeGraph::execute() {}
    void ComputePass::bindPipeline(const ComputePipeline&) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::bindSet(uint32_t, const ShaderResourceSet&, const uint32_t*, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::push(const void*, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::dispatch(uint32_t, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::memoryBarrier() { YR_DEBUG_ALERT("unreachable"); }
}
