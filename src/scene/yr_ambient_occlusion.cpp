#include "yr_ambient_occlusion.h"
#include "yr_lit.h"
#include "yr_scene.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/tonemap_vert_yrsh.h"
#include "scene/ao_gtao_frag_yrsh.h"
#include "scene/ao_blur_frag_yrsh.h"
#include "scene/ao_temporal_frag_yrsh.h"
#include "scene/ao_upsample_frag_yrsh.h"
#include "scene/deferred_lighting_vert_yrsh.h"
#include "scene/deferred_screen_frag_yrsh.h"
#include "scene/deferred_screen_probe_frag_yrsh.h"
#include "scene/deferred_screen_ssr_frag_yrsh.h"
#include "scene/deferred_screen_ao_ssr_frag_yrsh.h"
#include "scene/deferred_screen_probe_ssr_frag_yrsh.h"
#include "scene/deferred_screen_probe_ao_ssr_frag_yrsh.h"

#include <cmath>

namespace yr {
    AmbientOcclusion::AmbientOcclusion() {
        for (uint32_t i = 0; i < 4; ++i) {
            stages[i].owner = this;
            stages[i].stage = i;
        }
    }

    // 안의 패스 노드(stages)는 이 노드의 선행이라 그 소멸자가 연결을 끊습니다(멤버가 이 노드보다 먼저 소멸).
    AmbientOcclusion::~AmbientOcclusion() {
        if (view) { view->setAmbientOcclusion(nullptr); }
    }

    bool AmbientOcclusion::create() {
        if (isCreated()) { return true; }
        if (!Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)) {   // 머리말 "포맷"
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
            return false;
        }
        ShaderModuleCreationOptions so;
        so.data = tonemap_vert_yrsh;
        so.size = tonemap_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        so.data = ao_gtao_frag_yrsh;
        so.size = ao_gtao_frag_yrsh_size;
        ShaderModule gs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        so.data = ao_blur_frag_yrsh;
        so.size = ao_blur_frag_yrsh_size;
        ShaderModule bs = gs ? Graphics::createShaderModule(so) : ShaderModule();
        so.data = ao_temporal_frag_yrsh;
        so.size = ao_temporal_frag_yrsh_size;
        ShaderModule ts = bs ? Graphics::createShaderModule(so) : ShaderModule();
        so.data = ao_upsample_frag_yrsh;
        so.size = ao_upsample_frag_yrsh_size;
        ShaderModule us = ts ? Graphics::createShaderModule(so) : ShaderModule();
        PipelineCreationOptions po;
        po.vertexShader = &vs;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.targets.color[0] = TextureFormat::RG16_FLOAT;
        po.fragmentShader = &gs;
        Pipeline gp = us ? Graphics::createPipeline(po) : Pipeline();
        po.fragmentShader = &bs;
        Pipeline bp = gp ? Graphics::createPipeline(po) : Pipeline();
        po.fragmentShader = &ts;
        Pipeline tp = bp ? Graphics::createPipeline(po) : Pipeline();
        po.fragmentShader = &us;
        po.targets.color[0] = TextureFormat::R8_UNORM;
        Pipeline up = tp ? Graphics::createPipeline(po) : Pipeline();
        SamplerCreationOptions sa;
        sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
        sa.addressU = sa.addressV = sa.addressW = AddressMode::CLAMP_TO_EDGE;
        Sampler point = up ? Graphics::createSampler(sa) : Sampler();
        sa.magFilter = sa.minFilter = Filter::LINEAR;
        Sampler linear = point ? Graphics::createSampler(sa) : Sampler();
        if (!linear) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("AmbientOcclusion::create: 셰이더·파이프라인·샘플러를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        gtaoShader = gs;
        blurShader = bs;
        temporalShader = ts;
        upsampleShader = us;
        gtaoPipeline = gp;
        blurPipeline = bp;
        temporalPipeline = tp;
        pointSampler = point;
        linearSampler = linear;
        upsamplePipeline = up;   // isCreated 의 기준이라 끝에
        return true;
    }

    bool AmbientOcclusion::setInput(const AmbientOcclusionInput& in) {
        if (!isCreated()) { YR_DEBUG_ALERT("AmbientOcclusion::setInput: 만들기 전"); return false; }
        if (!in.depth && !in.normal && !in.motion) {
            input = in;
            release();
            return true;
        }
        if (!in.depth || !in.normal || !in.motion) { YR_DEBUG_ALERT("AmbientOcclusion::setInput: 깊이·법선·모션 중 일부만 빔"); return false; }
        if (in.encoding != ProbeNormalEncoding::OCTAHEDRAL && in.encoding != ProbeNormalEncoding::GBUFFER) {
            YR_DEBUG_ALERT("AmbientOcclusion::setInput: 법선 부호화가 열거형 밖", static_cast<uint32_t>(in.encoding));
            return false;
        }
        if (in.motionChannels != TemporalAAMotion::RG && in.motionChannels != TemporalAAMotion::GB) {
            YR_DEBUG_ALERT("AmbientOcclusion::setInput: 모션 칸이 열거형 밖", static_cast<uint32_t>(in.motionChannels));
            return false;
        }
        const uint32_t w = in.depth.width(), h = in.depth.height();
        if (in.normal.width() != w || in.normal.height() != h || in.motion.width() != w || in.motion.height() != h) {
            YR_DEBUG_ALERT("AmbientOcclusion::setInput: 입력 크기가 다름", w, h);
            return false;
        }
        input = in;
        if (!outputTexture || w != width || h != height) {
            release();
            width = w;
            height = h;
            if (!fit()) { release(); return false; }
        }
        if (!makeSets()) { release(); return false; }
        return true;
    }

    void AmbientOcclusion::release() {
        setPredecessor(INTERNAL_KEY, nullptr);
        for (StageNode& s : stages) { s.node.reset(); }
        history = TemporalHistory();
        historyPasses[0] = historyPasses[1] = RenderPass();
        gtaoSet = blurSet = ShaderResourceSet();
        temporalSets[0] = temporalSets[1] = upsampleSets[0] = upsampleSets[1] = ShaderResourceSet();
        outputTexture = Texture();
        width = height = halfWidth = halfHeight = 0;
        running = false;
        fresh = false;
        usedHistory = false;
    }

    bool AmbientOcclusion::fit() {
        halfWidth = (width + 1) / 2;
        halfHeight = (height + 1) / 2;
        RenderPassCreationOptions o;
        o.width = halfWidth;
        o.height = halfHeight;
        o.color[0].format = TextureFormat::RG16_FLOAT;
        o.color[0].load = LoadOp::DONT_CARE;   // 전체를 덮어 그림
        o.color[0].sampledAfter = true;        // 다음 단계(기록은 다음 프레임도)가 읽음
        RenderPass gtaoPass = Graphics::createRenderPass(o);
        RenderPass blurPass = gtaoPass ? Graphics::createRenderPass(o) : RenderPass();
        if (!blurPass || !history.advance(o, false)) { return false; }   // 기록: 처음이라 새로 만듦(기록 없음)
        historyShape = o;
        historyPasses[0] = history.current();
        historyPasses[1] = history.previous();
        o.width = width;
        o.height = height;
        o.color[0].format = TextureFormat::R8_UNORM;
        RenderPass upsamplePass = Graphics::createRenderPass(o);
        if (!upsamplePass) { return false; }
        const RenderPass* passes[4] = { &gtaoPass, &blurPass, &historyPasses[0], &upsamplePass };
        const char* const names[4] = { "ao.gtao", "ao.blur", "ao.history", "ao.upsample" };   // GPU 측정·디버거 패스 표시(spec-29 GT ⑤a)
        for (uint32_t i = 0; i < 4; ++i) {
            stages[i].node.reset(new PassGraph(*passes[i], &stages[i]));
            stages[i].node->setDebugName(names[i]);
            if (i > 0) { stages[i].node->setPredecessor(0, stages[i - 1].node.get()); }
        }
        setPredecessor(INTERNAL_KEY, stages[3].node.get());
        outputTexture = upsamplePass.colorTarget(0);
        fresh = true;
        return true;
    }

    bool AmbientOcclusion::makeSets() {
        ShaderResourceSetCreationOptions s;
        s.set = 0;
        const Sampler* point[1] = { &pointSampler };
        const Sampler* both[2] = { &pointSampler, &linearSampler };
        {   // GTAO: 깊이·법선
            const Texture* ts[2] = { &input.depth, &input.normal };
            s.shader = &gtaoShader;
            s.textures = ts;
            s.textureCount = 2;
            s.samplers = point;
            s.samplerCount = 1;
            gtaoSet = Graphics::createShaderResourceSet(s);
        }
        const Texture gtaoOut = stages[0].node->getPass().colorTarget(0);
        const Texture blurOut = stages[1].node->getPass().colorTarget(0);
        if (gtaoSet) {   // 흐림: GTAO 결과
            const Texture* ts[1] = { &gtaoOut };
            s.shader = &blurShader;
            s.textures = ts;
            s.textureCount = 1;
            blurSet = Graphics::createShaderResourceSet(s);
        }
        const Texture h0 = historyPasses[0].colorTarget(0), h1 = historyPasses[1].colorTarget(0);
        for (uint32_t k = 0; k < 2 && blurSet; ++k) {   // 시간: 흐림 결과·모션·지난 기록 / 업샘플: 깊이·이번 기록
            const Texture* ts[3] = { &blurOut, &input.motion, k == 0 ? &h1 : &h0 };
            s.shader = &temporalShader;
            s.textures = ts;
            s.textureCount = 3;
            s.samplers = both;
            s.samplerCount = 2;
            temporalSets[k] = Graphics::createShaderResourceSet(s);
            const Texture* us[2] = { &input.depth, k == 0 ? &h0 : &h1 };
            s.shader = &upsampleShader;
            s.textures = us;
            s.textureCount = 2;
            s.samplers = point;
            s.samplerCount = 1;
            upsampleSets[k] = temporalSets[k] ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
            if (!upsampleSets[k]) { break; }
        }
        if (!upsampleSets[1]) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("AmbientOcclusion: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        return true;
    }

    void AmbientOcclusion::setRadius(float r) {
        if (!(r > 0.0f && std::isfinite(r))) { YR_DEBUG_ALERT("AmbientOcclusion::setRadius: > 0 유한이 아님"); return; }
        radius = r;
    }

    void AmbientOcclusion::setStepCount(uint32_t n) {
        if (n < 1 || n > 16) { YR_DEBUG_ALERT("AmbientOcclusion::setStepCount: 1 ~ 16 밖", n); return; }
        steps = n;
    }

    void AmbientOcclusion::setTemporalBlend(float a) {
        if (!(a > 0.0f && a <= 1.0f)) { YR_DEBUG_ALERT("AmbientOcclusion::setTemporalBlend: 0 < a <= 1 밖"); return; }
        blend = a;
    }

    uint64_t AmbientOcclusion::memorySize() const {
        if (!outputTexture) { return 0; }
        return uint64_t(halfWidth) * halfHeight * 4 * 4 + uint64_t(width) * height;
    }

    void AmbientOcclusion::update(const UniformBuffer& viewBuffer, uint32_t slot, bool cut) {
        const bool missed = running;   // 지난 갱신 뒤 실행이 돌지 않음 — 기록이 지난 프레임 것이 아님
        running = false;
        if (!isCreated() || !outputTexture || !viewBuffer) { return; }
        if (viewBuffer.get() != viewBufferHandle) {   // 세트 1(보기 UBO, 동적): GTAO·업샘플
            const UniformBuffer* dyn[1] = { &viewBuffer };
            const ShaderModule* shaders[2] = { &gtaoShader, &upsampleShader };
            ShaderResourceSetCreationOptions s;
            s.set = 1;
            s.dynamicUniformBuffers = dyn;
            s.dynamicUniformBufferCount = 1;
            viewBufferHandle = nullptr;
            for (uint32_t i = 0; i < 2; ++i) {
                s.shader = shaders[i];
                viewSets[i] = Graphics::createShaderResourceSet(s);
                if (!viewSets[i]) {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                        YR_DEBUG_ALERT("AmbientOcclusion: 보기 세트를 만들지 못함", i, static_cast<uint32_t>(Graphics::lastResult()));
                    }
                    return;
                }
            }
            viewBufferHandle = viewBuffer.get();
        }
        if (fresh) {   // 막 만든 기록: 넘기지 않고 첫 패스에 그림
            fresh = false;
            usedHistory = false;
        }
        else {
            if (!history.advance(historyShape, cut || missed)) { return; }
            usedHistory = history.valid();
        }
        current = history.current().get() == historyPasses[0].get() ? 0u : 1u;
        stages[2].node->setPass(history.current());
        viewSlot = slot;
        noise = nextNoise;
        nextNoise = (nextNoise + 1u) & 63u;
        running = true;
    }

    void AmbientOcclusion::execute() {
        running = false;   // 안의 노드가 다 기록함
    }

    void AmbientOcclusion::StageNode::record(RenderPass& pass) {
        AmbientOcclusion& o = *owner;
        if (!o.running) { return; }
        // push.params(정점 셰이더 tonemap.vert 와 같은 블록): x·y = 0(뒤집기·회전 없음 — 오프스크린), z·w = 단계마다(셰이더 머리)
        float push[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        DrawItem d;
        if (stage == 0 || stage == 3) {   // 보기 UBO 를 읽는 단계
            d.sets[1] = &o.viewSets[stage == 0 ? 0 : 1];
            d.dynamicIndices = &o.viewSlot;
            d.dynamicIndexCount = 1;
        }
        d.push = push;
        d.pushSize = sizeof(push);
        d.count = 3;
        if (stage == 0) {
            d.pipeline = &o.gtaoPipeline;
            d.sets[0] = &o.gtaoSet;
            push[2] = o.radius;
            const uint32_t code = (o.steps - 1u) | (o.input.encoding == ProbeNormalEncoding::GBUFFER ? 16u : 0u) | (o.noise << 5);
            push[3] = float(code);
        }
        else if (stage == 1) {
            d.pipeline = &o.blurPipeline;
            d.sets[0] = &o.blurSet;
        }
        else if (stage == 2) {
            d.pipeline = &o.temporalPipeline;
            d.sets[0] = &o.temporalSets[o.current];
            push[2] = o.usedHistory ? o.blend : -o.blend;
            push[3] = o.input.motionChannels == TemporalAAMotion::GB ? 1.0f : 0.0f;
        }
        else {
            d.pipeline = &o.upsamplePipeline;
            d.sets[0] = &o.upsampleSets[o.current];
        }
        pass.record(d);
    }

    // ================================================================ ScreenSpaceComposite(선언은 yr_lit.h)

    ScreenSpaceComposite::~ScreenSpaceComposite() {
        if (node && hasSuccessor(node) && node->getRecorder() == this) { node->setRecorder(nullptr); }
    }

    bool ScreenSpaceComposite::create(const LitPipeline& pipeline) {
        // 합성은 가림·반사만(접촉은 조명 패스 — 머리말 "접촉 판 deferred")
        if (!pipeline.isCreated() || pipeline.getOutput() != LitOutput::HDR
            || !(pipeline.getScreenSpace() & (BitFlags<LitScreenSpace>(LitScreenSpace::AMBIENT_OCCLUSION) | LitScreenSpace::REFLECTION)).any()) {
            YR_DEBUG_ALERT("ScreenSpaceComposite::create: 만들지 않았거나 HDR·가림·반사 효과가 아닌 LitPipeline");
            return false;
        }
        const bool probes_ = pipeline.getIndirectMode() == LitIndirectMode::PROBES;
        const BitFlags<LitScreenSpace> screen_ = pipeline.getScreenSpace();
        if (isCreated() && probes_ == probes && screen_ == screen) { return true; }
        const bool aoOn = screen_.has(LitScreenSpace::AMBIENT_OCCLUSION), ssrOn = screen_.has(LitScreenSpace::REFLECTION);
        ShaderModuleCreationOptions so;
        so.data = deferred_lighting_vert_yrsh;
        so.size = deferred_lighting_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        if (probes_ && aoOn && ssrOn) { so.data = deferred_screen_probe_ao_ssr_frag_yrsh; so.size = deferred_screen_probe_ao_ssr_frag_yrsh_size; }
        else if (probes_ && ssrOn) { so.data = deferred_screen_probe_ssr_frag_yrsh; so.size = deferred_screen_probe_ssr_frag_yrsh_size; }
        else if (probes_) { so.data = deferred_screen_probe_frag_yrsh; so.size = deferred_screen_probe_frag_yrsh_size; }
        else if (aoOn && ssrOn) { so.data = deferred_screen_ao_ssr_frag_yrsh; so.size = deferred_screen_ao_ssr_frag_yrsh_size; }
        else if (ssrOn) { so.data = deferred_screen_ssr_frag_yrsh; so.size = deferred_screen_ssr_frag_yrsh_size; }
        else { so.data = deferred_screen_frag_yrsh; so.size = deferred_screen_frag_yrsh_size; }
        ShaderModule fs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        SamplerCreationOptions sa;
        sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
        Sampler smp = fs ? Graphics::createSampler(sa) : Sampler();
        if (!smp) {
            // 프로브 판 블롭이 없는 백엔드는 조용히(원인은 lastResult)
            if (!probes_ && Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ScreenSpaceComposite::create: 셰이더·샘플러를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        fragmentShader = fs;
        nearest = smp;
        probes = probes_;
        screen = screen_;
        cache.clear();
        sourceSet = ShaderResourceSet();
        return true;
    }

    bool ScreenSpaceComposite::setSources(const Texture& accumulation, const Texture& baseColor, const Texture& normal, const Texture& depth,
                                          const Texture& occlusion, const Texture& material, const Texture& reflection) {
        const bool aoOn = screen.has(LitScreenSpace::AMBIENT_OCCLUSION), ssrOn = screen.has(LitScreenSpace::REFLECTION);
        if (!isCreated() || !accumulation || !baseColor || !normal || !depth || (aoOn && !occlusion) || (ssrOn && (!material || !reflection))) {
            YR_DEBUG_ALERT("ScreenSpaceComposite::setSources: 만들기 전이거나 판에 필요한 텍스처가 빔");
            return false;
        }
        // 세트 0 배치(deferred_screen_main.glsl): 누적, 기본색, 법선·거칠기, 깊이[, 가림][, 재질, 반사]
        const Texture* t[7] = { &accumulation, &baseColor, &normal, &depth };
        uint32_t count = 4;
        if (aoOn) { t[count++] = &occlusion; }
        if (ssrOn) {
            t[count++] = &material;
            t[count++] = &reflection;
        }
        const Sampler* s[1] = { &nearest };
        ShaderResourceSetCreationOptions o;
        o.shader = &fragmentShader;
        o.set = 0;
        o.textures = t;
        o.textureCount = count;
        o.samplers = s;
        o.samplerCount = 1;
        ShaderResourceSet made = Graphics::createShaderResourceSet(o);
        if (!made) { return false; }
        sourceSet = made;
        return true;
    }

    void ScreenSpaceComposite::setView(const View3D* view_, uint32_t sceneIndex_) {
        view = view_;
        sceneIndex = sceneIndex_;
    }

    bool ScreenSpaceComposite::setTarget(PassGraph* node_, int key_) {
        if (!node_) { YR_DEBUG_ALERT("ScreenSpaceComposite::setTarget: nullptr"); return false; }
        if (node_->getRecorder() && node_->getRecorder() != this) { YR_DEBUG_ALERT("ScreenSpaceComposite::setTarget: 노드에 다른 기록 콜백이 있음"); return false; }
        clearTarget();
        node_->setRecorder(this);
        node_->setPredecessor(key_, static_cast<ExecGraph*>(this));
        node = node_;
        key = key_;
        return true;
    }

    void ScreenSpaceComposite::clearTarget() {
        if (node && hasSuccessor(node)) {
            if (node->getRecorder() == this) { node->setRecorder(nullptr); }
            if (node->getPredecessor(key) == static_cast<ExecGraph*>(this)) { node->setPredecessor(key, nullptr); }
        }
        node = nullptr;
    }

    void ScreenSpaceComposite::execute() {
        if (!node || !isCreated()) { return; }
        const TargetLayout layout = node->getPass().targetLayout();
        for (const Cached& c : cache) {
            if (c.layout == layout) { return; }
        }
        PipelineCreationOptions po;
        po.vertexShader = &vertexShader;
        po.fragmentShader = &fragmentShader;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.targets = layout;
        Cached c{ layout, Graphics::createPipeline(po) };
        if (!c.pipeline) {
            if (Graphics::lastResult() == GfxResult::DEVICE_LOST) { return; }
            YR_DEBUG_ALERT("ScreenSpaceComposite: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
        }
        cache.pushBack(std::move(c));
    }

    void ScreenSpaceComposite::record(RenderPass& pass) {
        if (!sourceSet || !view) { return; }
        const ShaderResourceSet& viewSet = probes ? view->probeViewSet() : view->viewSet();
        if (!viewSet) { return; }
        const TargetLayout layout = pass.targetLayout();
        const Cached* cached = nullptr;
        for (const Cached& c : cache) {
            if (c.layout == layout) { cached = &c; break; }
        }
        if (!cached || !cached->pipeline) { return; }
        const uint32_t slot = view->viewSlot(pass, sceneIndex);
        const ClipConvention c = pass.clipConvention();
        const float params[4] = {
            float(pass.rotationQuarters()),
            (c == ClipConvention::Z_MINUS1 || c == ClipConvention::Z_MINUS1_Y_FLIPPED) ? 1.0f : 0.0f,
            0.0f,
            0.0f,
        };
        DrawItem d;
        d.pipeline = &cached->pipeline;
        d.sets[0] = &sourceSet;
        d.sets[1] = &viewSet;
        d.dynamicIndices = &slot;
        d.dynamicIndexCount = 1;
        d.push = params;
        d.pushSize = sizeof(params);
        d.count = 3;
        pass.record(d);
    }
}
