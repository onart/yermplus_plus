// 컴퓨트가 없는 백엔드(GLES 3.0·WebGL 2)가 링크하는 빈 정의입니다(yr_gfx_resource.h 의 StorageBuffer·ComputePipeline,
// yr_gfx_pass.h 의 ComputePass·ComputeGraph::execute·RenderPass::drawIndirect). GLES 3.1 컴퓨트는 범위 밖이라(spec-04j §8) "아직 안 함"이 아니라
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

    StorageBuffer Graphics::meshStorage(const Mesh&) {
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

    // 간접 그리기(spec-34 IBa 축 4): 인자를 담을 저장 버퍼가 없어(생성이 RESOURCE_TYPE) args 는 늘 빈 핸들입니다. 기록 중인 패스에서
    // 불릴 수는 있으므로 알리고 건너뜁니다. 흉내 폴백(인자를 CPU 로 읽어 직접 그리기)은 두지 않습니다.
    void RenderPass::drawIndirect(const Mesh*, const StorageBuffer&, uint32_t, uint32_t, uint32_t, const Mesh*) {
        YR_DEBUG_ALERT("RenderPass::drawIndirect: this backend has no indirect draws (no storage buffers, GLES 3.0 / WebGL 2)");
    }

    void RenderPass::drawIndirectCount(const Mesh*, const StorageBuffer&, uint32_t, const StorageBuffer&, uint32_t, uint32_t, uint32_t, const Mesh*) {
        YR_DEBUG_ALERT("RenderPass::drawIndirectCount: this backend has no indirect draws (no storage buffers, GLES 3.0 / WebGL 2)");
    }

    void ComputeGraph::execute() {}
    void ComputePass::bindPipeline(const ComputePipeline&) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::bindSet(uint32_t, const ShaderResourceSet&, const uint32_t*, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::push(const void*, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::dispatch(uint32_t, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::dispatchIndirect(const StorageBuffer&, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void ComputePass::memoryBarrier() { YR_DEBUG_ALERT("unreachable"); }
}
