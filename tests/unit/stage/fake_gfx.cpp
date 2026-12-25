// 시험용 가짜 그래픽스 백엔드(test_stage_scene). 엔진 앞면이 부르는 백엔드 함수를 정의합니다.
//   메시만 가짜 객체를 만들어 돌려주고(만든 수·지운 수를 셈), 나머지 생성은 빈 핸들입니다. 씬 갱신·보기는 돌리지 않습니다.
// 백엔드 TU 가 정의하는 함수 목록은 링크 오류에서 모은 것입니다(엔진이 백엔드 함수를 늘리면 여기도 늘림).
// 씬 기능(AO·SSR·접촉 그림자·RT 마스크·프로브 GI)의 update 는 View3D::execute 만 부르고 시험은 보기를 돌리지 않으므로 빈 정의입니다
// (그 TU 는 구운 셰이더 헤더가 있어야 컴파일됨).

#include "../../../src/core/yr_gfx.h"
#include "../../../src/core/yr_gfx_pass.h"
#include "../../../src/scene/yr_ambient_occlusion.h"
#include "../../../src/scene/yr_contact_shadow.h"
#include "../../../src/scene/yr_probe_gi.h"
#include "../../../src/scene/yr_ray_shadow_mask.h"
#include "../../../src/scene/yr_screen_reflection.h"

namespace yr {
    int g_fakeMeshCreated = 0;
    int g_fakeMeshDisposed = 0;
    bool g_fakeMeshFail = false;

    bool detail::isLostObject(const GfxObject*) noexcept { return false; }   // 애셋 로더의 replace 가 봄(spec-62)
    bool detail::refillLost(GfxObject*, GfxObject*) { return false; }
    Mesh Graphics::createMesh(const MeshCreationOptions&) {
        if (g_fakeMeshFail) { return Mesh(); }
        ++g_fakeMeshCreated;
        return Mesh(new detail::GfxObject());
    }
    void Mesh::disposeValue() {
        ++g_fakeMeshDisposed;
        delete get();
    }

    UniformBuffer Graphics::createUniformBuffer(const UniformBufferCreationOptions&) { return UniformBuffer(); }
    StorageBuffer Graphics::createStorageBuffer(const StorageBufferCreationOptions&) { return StorageBuffer(); }
    Sampler Graphics::createSampler(const SamplerCreationOptions&) { return Sampler(); }
    Pipeline Graphics::createPipeline(const PipelineCreationOptions&) { return Pipeline(); }
    ShaderResourceSet Graphics::createShaderResourceSet(const ShaderResourceSetCreationOptions&) { return ShaderResourceSet(); }
    AccelerationStructure Graphics::createBottomLevel(const Mesh&, const BottomLevelCreationOptions&) { return AccelerationStructure(); }
    AccelerationStructure Graphics::createTopLevel(uint32_t, const TopLevelCreationOptions&) { return AccelerationStructure(); }
    RenderPass Graphics::createRenderPass(const RenderPassCreationOptions&) { return RenderPass(); }
    bool Graphics::supports(GfxFeature) { return false; }
    GfxResult Graphics::lastResult() { return GfxResult::OK; }

    void AccelerationStructure::disposeValue() {}
    void ComputePipeline::disposeValue() {}
    void Pipeline::disposeValue() {}
    void RenderPass::disposeValue() {}
    void Sampler::disposeValue() {}
    void ShaderModule::disposeValue() {}
    void ShaderResourceSet::disposeValue() {}
    void StorageBuffer::disposeValue() {}
    void Texture::disposeValue() {}
    void UniformBuffer::disposeValue() {}

    bool AccelerationStructure::update(const AccelerationInstance*, uint32_t) { return false; }
    uint32_t AccelerationStructure::capacity() const { return 0; }
    uint64_t AccelerationStructure::memorySize() const { return 0; }
    bool StorageBuffer::update(const void*, uint32_t, uint32_t, uint32_t) { return false; }
    bool StorageBuffer::updateRange(const void*, uint32_t, uint32_t, uint32_t) { return false; }
    bool UniformBuffer::update(const void*, uint32_t, uint32_t, uint32_t) { return false; }
    bool UniformBuffer::updateRange(const void*, uint32_t, uint32_t, uint32_t) { return false; }
    MeshByteLayout Mesh::byteLayout() const { return {}; }
    void detail::setGfxResult(GfxResult, GfxReason) {}

    uint32_t RenderPass::width() const { return 0; }
    uint32_t RenderPass::height() const { return 0; }
    uint32_t RenderPass::rotationQuarters() const { return 0; }
    TargetLayout RenderPass::targetLayout() const { return TargetLayout{}; }
    ClipConvention RenderPass::clipConvention() const { return ClipConvention::STANDARD; }
    Texture RenderPass::depthTarget() const { return Texture(); }
    void RenderPass::setViewport(float, float, float, float) {}
    void RenderPass::setScissor(int32_t, int32_t, uint32_t, uint32_t) {}
    void RenderPass::record(const DrawItem&) {}
    RenderPass RenderPassChain::pass(uint32_t) const { return RenderPass(); }
    TargetLayout PresentGraph::targetLayout() const { return TargetLayout{}; }
    uint32_t PresentGraph::passWidth() const { return 0; }
    uint32_t PresentGraph::passHeight() const { return 0; }
    uint32_t PresentGraph::passRotationQuarters() const { return 0; }

    GfxGraph::GfxGraph() {}
    GfxGraph::~GfxGraph() {}
    void GfxGraph::setPredecessor(int key, ExecGraph* pred) { ExecGraph::setPredecessor(key, pred); }
    void GfxGraph::setPredecessor(int key, std::nullptr_t) { ExecGraph::setPredecessor(key, nullptr); }
    ComputeGraph::ComputeGraph(ComputeRecorder* r) : recorder(r) {}
    ComputeGraph::~ComputeGraph() {}
    void ComputeGraph::execute() {}
    void ComputePass::memoryBarrier() {}
    void ComputePass::build(const AccelerationStructure&) {}
    void ComputePass::refit(const AccelerationStructure&, bool) {}
    void ComputePass::copyMesh(const Mesh&, const StorageBuffer&, uint64_t) {}

    void AmbientOcclusion::update(const UniformBuffer&, uint32_t, bool) {}
    void ScreenSpaceReflection::update(const UniformBuffer&, uint32_t, bool) {}
    void ContactShadow::update(const UniformBuffer&, uint32_t) {}
    bool RayShadowMask::update(const UniformBuffer&, uint32_t, uint32_t, const Array<uint32_t>&, const StorageBuffer*) { return false; }
    void ProbeGI::update(const vec3&, const cmat4&, const vec4&, const vec4&, const UniformBuffer&, uint32_t, bool) {}
}
