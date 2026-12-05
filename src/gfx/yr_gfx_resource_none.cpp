// 리소스를 아직 구현하지 않은 백엔드가 링크하는 빈 정의입니다(yr_gfx_resource.h).
// 생성은 모두 UNSUPPORTED 로 실패하므로 비어 있지 않은 핸들이 생기지 않고, 핸들 멤버 함수는 불릴 일이 없습니다.
// 백엔드가 리소스를 구현하면 그 백엔드의 sources.cmake 에서 이 파일을 뺍니다.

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

    Mesh Graphics::createMesh(const MeshCreationOptions&) { return unsupported<Mesh>(); }
    UniformBuffer Graphics::createUniformBuffer(const UniformBufferCreationOptions&) { return unsupported<UniformBuffer>(); }
    Texture Graphics::createTexture(const TextureCreationOptions&) { return unsupported<Texture>(); }
    Sampler Graphics::createSampler(const SamplerCreationOptions&) { return unsupported<Sampler>(); }
    ShaderModule Graphics::createShaderModule(const ShaderModuleCreationOptions&) { return unsupported<ShaderModule>(); }
    Pipeline Graphics::createPipeline(const PipelineCreationOptions&) { return unsupported<Pipeline>(); }
    ShaderResourceSet Graphics::createShaderResourceSet(const ShaderResourceSetCreationOptions&) { return unsupported<ShaderResourceSet>(); }

    void Graphics::beginUploadBatch() {}
    void Graphics::endUploadBatch() {}

    bool Graphics::supports(GfxFeature) { return false; }
    const GfxLimits& Graphics::limits() {
        static const GfxLimits NONE{};
        return NONE;
    }
    bool Graphics::isDeviceReady() { return false; }
    bool Graphics::supportsFormat(TextureFormat, FormatUsage, uint32_t) { return false; }

    // 아래는 비어 있지 않은 핸들에서만 불리므로 닿지 않습니다.
    void Mesh::disposeValue() { YR_DEBUG_ALERT("unreachable"); }
    bool Mesh::update(const void*, uint32_t, const void*, uint32_t) { YR_DEBUG_ALERT("unreachable"); return false; }
    bool Mesh::updateRange(const void*, uint32_t, uint32_t, const void*, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); return false; }
    bool Mesh::isUploaded() const { YR_DEBUG_ALERT("unreachable"); return false; }

    void UniformBuffer::disposeValue() { YR_DEBUG_ALERT("unreachable"); }
    bool UniformBuffer::update(const void*, uint32_t, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); return false; }
    bool UniformBuffer::updateRange(const void*, uint32_t, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); return false; }
    bool UniformBuffer::isUploaded() const { YR_DEBUG_ALERT("unreachable"); return false; }

    void Sampler::disposeValue() { YR_DEBUG_ALERT("unreachable"); }

    void Texture::disposeValue() { YR_DEBUG_ALERT("unreachable"); }
    uint32_t Texture::width() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    uint32_t Texture::height() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    bool Texture::isUploaded() const { YR_DEBUG_ALERT("unreachable"); return false; }
    Texture Texture::stencil() const { YR_DEBUG_ALERT("unreachable"); return {}; }
    bool Texture::updateRegion(const void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); return false; }

    void ShaderModule::disposeValue() { YR_DEBUG_ALERT("unreachable"); }
    ShaderStage ShaderModule::stage() const { YR_DEBUG_ALERT("unreachable"); return ShaderStage::VERTEX; }

    void Pipeline::disposeValue() { YR_DEBUG_ALERT("unreachable"); }

    void ShaderResourceSet::disposeValue() { YR_DEBUG_ALERT("unreachable"); }

    // ---- 패스(yr_gfx_pass.h) ----
    RenderPass Graphics::createRenderPass(const RenderPassCreationOptions&) { return unsupported<RenderPass>(); }
    TargetLayout PresentGraph::targetLayout() const {
        TargetLayout t;
        t.color[0] = TextureFormat::NONE;
        return t;
    }
    uint32_t PresentGraph::passWidth() const { return 0; }
    uint32_t PresentGraph::passHeight() const { return 0; }
    uint32_t PresentGraph::passRotationQuarters() const { return 0; }
    void PassGraph::execute() {}
    void RenderPass::disposeValue() { YR_DEBUG_ALERT("unreachable"); }
    uint32_t RenderPass::width() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    uint32_t RenderPass::height() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    TargetLayout RenderPass::targetLayout() const { YR_DEBUG_ALERT("unreachable"); return TargetLayout{}; }
    uint32_t RenderPass::rotationQuarters() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    ClipConvention RenderPass::clipConvention() const { YR_DEBUG_ALERT("unreachable"); return NATIVE_CLIP_CONVENTION; }
    Texture RenderPass::colorTarget(uint32_t) const { YR_DEBUG_ALERT("unreachable"); return {}; }
    Texture RenderPass::depthTarget() const { YR_DEBUG_ALERT("unreachable"); return {}; }
    Texture RenderPass::stencilTarget() const { YR_DEBUG_ALERT("unreachable"); return {}; }
    void RenderPass::setViewport(float, float, float, float) { YR_DEBUG_ALERT("unreachable"); }
    void RenderPass::setScissor(int32_t, int32_t, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void RenderPass::bindPipeline(const Pipeline&) { YR_DEBUG_ALERT("unreachable"); }
    void RenderPass::bindSet(uint32_t, const ShaderResourceSet&, const uint32_t*, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void RenderPass::push(const void*, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void RenderPass::draw(const Mesh*, uint32_t, uint32_t, const Mesh*, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void RenderPass::record(const DrawItem&) { YR_DEBUG_ALERT("unreachable"); }
}

// ---- 렌더 패스 사슬 (spec-06f S7a) — 이 백엔드는 아직 폴백을 구현하지 않았습니다. 생성은 UNSUPPORTED(NOT_IMPLEMENTED)라
//      비어 있지 않은 사슬이 생기지 않고, 핸들 멤버 함수와 노드는 할 일이 없습니다 ----
namespace yr {
    RenderPassChain Graphics::createRenderPassChain(const RenderPassChainCreationOptions&) {
        detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
        return {};
    }
    void RenderPassChain::disposeValue() { YR_DEBUG_ALERT("unreachable"); }
    uint32_t RenderPassChain::width() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    uint32_t RenderPassChain::height() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    uint32_t RenderPassChain::subpassCount() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    RenderPass RenderPassChain::pass(uint32_t) const { YR_DEBUG_ALERT("unreachable"); return {}; }
    Texture RenderPassChain::colorTarget(uint32_t) const { YR_DEBUG_ALERT("unreachable"); return {}; }
    Texture RenderPassChain::depthTarget() const { YR_DEBUG_ALERT("unreachable"); return {}; }
    bool RenderPassChain::merged() const { YR_DEBUG_ALERT("unreachable"); return false; }
    void SubpassGraph::execute() {}

#if YR_GPU_PROFILE
    void detail::gfxDebugNameChanged(GfxObject*) noexcept {}   // 디버그 이름(spec-29 GT ③): 리소스가 없음
#endif
}
