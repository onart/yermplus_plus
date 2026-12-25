// DeferredLighting(G-buffer → 빛). 선언은 yr_lit.h.
#include "yr_lit.h"
#include "../core/yr_gfx.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"

#include <cmath>

#include "scene/deferred_lighting_vert_yrsh.h"
#include "scene/deferred_lighting_frag_yrsh.h"
#include "scene/deferred_lighting_tonemap_frag_yrsh.h"
#include "scene/deferred_lighting_tonemap_srgb_frag_yrsh.h"
#include "scene/deferred_lighting_cluster_frag_yrsh.h"
#include "scene/deferred_lighting_cluster_tonemap_frag_yrsh.h"
#include "scene/deferred_lighting_cluster_tonemap_srgb_frag_yrsh.h"
#include "scene/deferred_lighting_raymask_frag_yrsh.h"
#include "scene/deferred_lighting_raymask_cluster_frag_yrsh.h"
#include "scene/deferred_lighting_contact_frag_yrsh.h"

namespace yr {

    // ================================================================ DeferredLighting

    DeferredLighting::~DeferredLighting() {
        // 그래프 연결(노드 쪽 선행)은 ExecGraph 소멸자가 끊습니다. 기록 콜백은 여기서 비웁니다(노드가 살아 있고 아직 이것이 선행일 때만).
        if (node && hasSuccessor(node) && node->getRecorder() == this) { node->setRecorder(nullptr); }
        if (passNode && hasSuccessor(passNode) && passNode->getRecorder() == this) { passNode->setRecorder(nullptr); }
    }

    bool DeferredLighting::create(const LitPipeline& pipeline) {
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("DeferredLighting::create: 만들지 않은 LitPipeline"); return false; }
        const LitOutput output_ = pipeline.getOutput();
        const bool mask = pipeline.getShadowMode() == LitShadowMode::RAY_MASK;   // 마스크 판(머리말 "조명 패스", HDR 만)
        // 접촉 판(머리말 "접촉 판 deferred", HDR·SHADOW_MAP 만 — LitPipeline 이 거름): 마스크 판과 같이 나눈 보통 패스
        const bool contact = pipeline.getScreenSpace().has(LitScreenSpace::CONTACT_SHADOW);
        if (isCreated() && output_ == output && mask == maskMode && contact == contactMode) { return true; }
        if (isCreated() && (mask || contact) != (maskMode || contactMode) && (node || passNode)) {
            YR_DEBUG_ALERT("DeferredLighting::create: 타깃을 건 채 나눈 판(마스크·접촉) 여부를 바꿈(먼저 clearTarget)");
            return false;
        }
        ShaderModuleCreationOptions so;
        so.data = deferred_lighting_vert_yrsh;
        so.size = deferred_lighting_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED
        if (mask) { so.data = deferred_lighting_raymask_frag_yrsh; so.size = deferred_lighting_raymask_frag_yrsh_size; }
        else if (contact) { so.data = deferred_lighting_contact_frag_yrsh; so.size = deferred_lighting_contact_frag_yrsh_size; }
        else
#endif
        if (output_ == LitOutput::HDR) { so.data = deferred_lighting_frag_yrsh; so.size = deferred_lighting_frag_yrsh_size; }
        else { so.data = deferred_lighting_tonemap_frag_yrsh; so.size = deferred_lighting_tonemap_frag_yrsh_size; }
        ShaderModule fs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        // 마스크 판은 RT 판 표시라 RAY_QUERY 없는 백엔드에서 UNSUPPORTED(LitPipeline 이 이미 거름 — 조용히)
        if (mask && !fs) { return false; }
        ShaderModule fsSrgb;
        if (output_ == LitOutput::TONEMAPPED && fs) {
            so.data = deferred_lighting_tonemap_srgb_frag_yrsh;
            so.size = deferred_lighting_tonemap_srgb_frag_yrsh_size;
            fsSrgb = Graphics::createShaderModule(so);
        }
        const bool baseOk = fs && (output_ == LitOutput::HDR || fsSrgb);
        // forward+ 판: 저장 버퍼가 있는 백엔드만(접촉 판은 없음). 만들지 못하면 전체를 실패로 둡니다(LitPipeline 과 같음).
        ShaderModule cfs, cfsSrgb;
        const bool clusters = !contact && Graphics::supports(GfxFeature::STORAGE_BUFFER);
        if (clusters && baseOk) {
#if defined(YR_LIGHT3D_ADVANCED)   // 빌드 옵션 YERM_LIGHT3D_ADVANCED
            if (mask) { so.data = deferred_lighting_raymask_cluster_frag_yrsh; so.size = deferred_lighting_raymask_cluster_frag_yrsh_size; }
            else
#endif
            if (output_ == LitOutput::HDR) { so.data = deferred_lighting_cluster_frag_yrsh; so.size = deferred_lighting_cluster_frag_yrsh_size; }
            else { so.data = deferred_lighting_cluster_tonemap_frag_yrsh; so.size = deferred_lighting_cluster_tonemap_frag_yrsh_size; }
            cfs = Graphics::createShaderModule(so);
            if (output_ == LitOutput::TONEMAPPED && cfs) {
                so.data = deferred_lighting_cluster_tonemap_srgb_frag_yrsh;
                so.size = deferred_lighting_cluster_tonemap_srgb_frag_yrsh_size;
                cfsSrgb = Graphics::createShaderModule(so);
            }
        }
        Sampler smp;
        if ((mask || contact) && baseOk) {
            SamplerCreationOptions sa;
            sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
            smp = Graphics::createSampler(sa);
        }
        if (!baseOk || (clusters && !(cfs && (output_ == LitOutput::HDR || cfsSrgb))) || ((mask || contact) && !smp)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("DeferredLighting::create: 셰이더를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        maskMode = mask;
        contactMode = contact;
        nearest = smp;
        sourceSet = ShaderResourceSet();
        vertexShader = vs;
        fragmentShader = fs;
        srgbFragmentShader = fsSrgb;
        clusterFragmentShader = cfs;
        clusterSrgbFragmentShader = cfsSrgb;
        output = output_;
        cache.clear();
        inputSet = ShaderResourceSet();
        inputChain = RenderPassChain();
        return true;
    }

    void DeferredLighting::setView(const View3D* view_, uint32_t sceneIndex_) {
        view = view_;
        sceneIndex = sceneIndex_;
    }

    bool DeferredLighting::setTarget(SubpassGraph* node_, int key_) {
        if (!node_) { YR_DEBUG_ALERT("DeferredLighting::setTarget: nullptr"); return false; }
        if (maskMode || contactMode) { YR_DEBUG_ALERT("DeferredLighting::setTarget: 나눈 판(마스크·접촉)은 보통 패스(PassGraph)에 그림"); return false; }
        if (node_->getRecorder() && node_->getRecorder() != this) { YR_DEBUG_ALERT("DeferredLighting::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node_->setRecorder(this);
        node_->setPredecessor(key_, static_cast<ExecGraph*>(this));
        node = node_;
        key = key_;
        return true;
    }

    bool DeferredLighting::setTarget(PassGraph* node_, int key_) {
        if (!node_) { YR_DEBUG_ALERT("DeferredLighting::setTarget: nullptr"); return false; }
        if (!maskMode && !contactMode) { YR_DEBUG_ALERT("DeferredLighting::setTarget: 보통 패스 타깃은 나눈 판(마스크·접촉)만(만들기 전이거나 사슬 판)"); return false; }
        if (node_->getRecorder() && node_->getRecorder() != this) { YR_DEBUG_ALERT("DeferredLighting::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node_->setRecorder(this);
        node_->setPredecessor(key_, static_cast<ExecGraph*>(this));
        passNode = node_;
        key = key_;
        return true;
    }

    bool DeferredLighting::setSources(const Texture& baseColor, const Texture& normal, const Texture& material, const Texture& depth) {
        if ((!maskMode && !contactMode) || !baseColor || !normal || !material || !depth) {
            YR_DEBUG_ALERT("DeferredLighting::setSources: 나눈 판(마스크·접촉)이 아니거나(만들기 전) 빈 텍스처");
            return false;
        }
        const Texture* t[4] = { &baseColor, &normal, &material, &depth };
        const Sampler* s[1] = { &nearest };
        ShaderResourceSetCreationOptions o;
        o.shader = &fragmentShader;
        o.set = 0;
        o.textures = t;
        o.textureCount = 4;
        o.samplers = s;
        o.samplerCount = 1;
        ShaderResourceSet made = Graphics::createShaderResourceSet(o);
        if (!made) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) { YR_DEBUG_ALERT("DeferredLighting::setSources: 세트", static_cast<uint32_t>(Graphics::lastResult())); }
            return false;
        }
        sourceSet = made;
        return true;
    }

    void DeferredLighting::clearTarget() {
        if (node && hasSuccessor(node)) {   // 노드가 살아 있고 이것이 아직 선행일 때만
            if (node->getRecorder() == this) { node->setRecorder(nullptr); }
            if (node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
        }
        if (passNode && hasSuccessor(passNode)) {
            if (passNode->getRecorder() == this) { passNode->setRecorder(nullptr); }
            if (passNode->getPredecessor(key) == static_cast<ExecGraph*>(this)) { passNode->setPredecessor(key, nullptr); }
        }
        node = nullptr;
        passNode = nullptr;
        inputSet = ShaderResourceSet();
        inputChain = RenderPassChain();
    }

    void DeferredLighting::execute() {
        // 노드가 먼저 소멸하거나 키를 덮어쓰면 이것은 그 노드의 선행이 아니므로 실행되지 않는다. 그 정리는 clearTarget 몫.
        if ((!node && !passNode) || !isCreated()) { return; }
        const RenderPass pass = passNode ? passNode->getPass() : node->getChain().pass(node->getSubpass());
        if (!pass) { return; }
        // 입력 세트: 사슬을 갈아 끼웠으면 다시(세트 0 은 입력 첨부뿐이라 조각 셰이더 판끼리 레이아웃이 같음). 나눈 판은 setSources 의 세트.
        const RenderPassChain& chain = passNode ? inputChain : node->getChain();
        if (!passNode && inputChain.get() != chain.get()) {
            ShaderResourceSetCreationOptions o;
            o.shader = &fragmentShader;
            o.set = 0;
            o.inputChain = &chain;
            o.inputSubpass = node->getSubpass();
            inputSet = Graphics::createShaderResourceSet(o);
            if (!inputSet) {   // 다음 실행에서 다시
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("DeferredLighting: 입력 세트를 만들지 못함(사슬 꼴은 yr_lit.h 머리말)", static_cast<uint32_t>(Graphics::lastResult()));
                }
                inputChain = RenderPassChain();
                return;
            }
            inputChain = chain;
        }
        const TargetLayout layout = pass.targetLayout();
        for (const Cached& c : cache) {
            if (c.layout == layout) { return; }
        }
        const bool srgb = layout.color[0] == TextureFormat::RGBA8_SRGB || layout.color[0] == TextureFormat::BGRA8_SRGB;
        PipelineCreationOptions po;
        po.vertexShader = &vertexShader;
        po.fragmentShader = srgb && srgbFragmentShader ? &srgbFragmentShader : &fragmentShader;
        po.cullMode = Culling::NONE;   // 회전·뒤집기로 감김이 바뀜
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        if (output == LitOutput::HDR) {   // 빛을 누적에 더함
            po.alphaBlend[0] = AlphaBlend{ BlendOperator::ADD, BlendOperator::ADD, BlendFactor::ONE, BlendFactor::ONE, BlendFactor::ONE, BlendFactor::ONE };
        }
        po.targets = layout;
        Cached c{ layout, Graphics::createPipeline(po), Pipeline() };
        if (!c.pipeline) {
            if (Graphics::lastResult() == GfxResult::DEVICE_LOST) { return; }   // 다음 실행에서 다시
            YR_DEBUG_ALERT("DeferredLighting: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
        }
        if (c.pipeline && clusterFragmentShader) {
            po.fragmentShader = srgb && clusterSrgbFragmentShader ? &clusterSrgbFragmentShader : &clusterFragmentShader;
            c.clusterPipeline = Graphics::createPipeline(po);
            if (!c.clusterPipeline && Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("DeferredLighting: forward+ 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
        }
        cache.pushBack(std::move(c));
    }

    void DeferredLighting::record(RenderPass& pass) {
        static const BitFlags<LitScreenSpace> contactBits(LitScreenSpace::CONTACT_SHADOW);
        const ShaderResourceSet* splitSet = !view ? nullptr : maskMode ? &view->rayShadowMaskViewSet() : contactMode ? &view->screenSpaceViewSet(contactBits, false) : nullptr;
        if ((maskMode || contactMode) ? (!sourceSet || !splitSet || !*splitSet) : (!inputSet || !view || !view->viewSet())) { return; }
        const TargetLayout layout = pass.targetLayout();
        const Cached* cached = nullptr;
        for (const Cached& c : cache) {
            if (c.layout == layout) { cached = &c; break; }
        }
        if (!cached || !cached->pipeline) { return; }   // 이 배치는 아직 준비 전 또는 실패
        const uint32_t slot = view->viewSlot(pass, sceneIndex);
        // forward+: 보기가 클러스터 판 세트를 들고 이 칸에 클러스터가 있으면(View3D::record 와 같은 판정). 마스크 판은 forward+ 마스크 판.
        const ShaderResourceSet& clusterViewSet = maskMode ? view->rayShadowMaskClusterViewSet() : view->lightClusterViewSet();
        const bool clustered = cached->clusterPipeline && clusterViewSet && !view->lightClusterSlot(slot).empty();
        const ClipConvention c = pass.clipConvention();
        const float params[4] = {
            float(pass.rotationQuarters()),
            (c == ClipConvention::Z_MINUS1 || c == ClipConvention::Z_MINUS1_Y_FLIPPED) ? 1.0f : 0.0f,
            0.0f,
            0.0f,
        };
        const uint32_t dynamic[2] = { slot, slot };
        DrawItem d;
        d.pipeline = clustered ? &cached->clusterPipeline : &cached->pipeline;
        d.sets[0] = (maskMode || contactMode) ? &sourceSet : &inputSet;
        d.sets[1] = clustered ? &clusterViewSet : (maskMode || contactMode) ? splitSet : &view->viewSet();
        d.dynamicIndices = dynamic;
        d.dynamicIndexCount = clustered ? 2 : 1;
        d.push = params;
        d.pushSize = sizeof(params);
        d.count = 3;
        pass.record(d);
    }
}
