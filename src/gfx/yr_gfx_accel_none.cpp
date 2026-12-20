// ray query 가 없는 백엔드(D3D11·GL 4.6·GLES 3.0·WebGL 2·WebGPU)가 링크하는 빈 정의입니다(yr_gfx_resource.h 의 가속 구조 절,
// yr_gfx_pass.h 의 ComputePass::build). 이 API 들에는 ray query 가 없어 supports(RAY_QUERY) 가 늘 거짓이고, 생성은 UNSUPPORTED(NOT_IMPLEMENTED)
// 입니다(spec-09a RT2: Vulkan·D3D12 만). 생성이 모두 실패하므로 비어 있지 않은 핸들이 생기지 않고, 핸들 멤버 함수는 불릴 일이 없습니다.

#include "../core/yr_gfx.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"

namespace yr {

    AccelerationStructure Graphics::createBottomLevel(const Mesh&, const BottomLevelCreationOptions&) {
        detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
        return {};
    }

    AccelerationStructure Graphics::createTopLevel(uint32_t, const TopLevelCreationOptions&) {
        detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
        return {};
    }

    // 아래는 비어 있지 않은 핸들에서만 불리므로 닿지 않습니다(빈 핸들의 질의는 0·거짓).
    void AccelerationStructure::disposeValue() { YR_DEBUG_ALERT("unreachable"); }
    AccelerationStructureKind AccelerationStructure::kind() const { YR_DEBUG_ALERT("empty AccelerationStructure handle"); return AccelerationStructureKind::BOTTOM_LEVEL; }
    bool AccelerationStructure::update(const AccelerationInstance*, uint32_t) { YR_DEBUG_ALERT("unreachable"); return false; }
    bool AccelerationStructure::updateRange(const AccelerationInstance*, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); return false; }
    uint32_t AccelerationStructure::capacity() const { return 0; }
    uint32_t AccelerationStructure::instanceCount() const { return 0; }
    uint64_t AccelerationStructure::memorySize() const { return 0; }
    bool AccelerationStructure::isBuilt() const { return false; }

    void ComputePass::build(const AccelerationStructure&) { YR_DEBUG_ALERT("ComputePass::build: no ray query on this backend"); }
    void ComputePass::refit(const AccelerationStructure&, bool) { YR_DEBUG_ALERT("ComputePass::refit: no ray query on this backend"); }

    // 기하 풀(spec-09b RT3b)의 메시 복사는 지금 ray query 백엔드만입니다(yr_gfx_pass.h ComputePass::copyMesh — 후반 RT3e 가 넓힘).
    MeshByteLayout Mesh::byteLayout() const { YR_DEBUG_ALERT("Mesh::byteLayout: not implemented on this backend yet"); return {}; }
    void ComputePass::copyMesh(const Mesh&, const StorageBuffer&, uint64_t) { YR_DEBUG_ALERT("ComputePass::copyMesh: not implemented on this backend yet"); }
}
