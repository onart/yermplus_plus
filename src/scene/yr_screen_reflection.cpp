#include "yr_screen_reflection.h"
#include "yr_scene.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/tonemap_vert_yrsh.h"
#include "scene/ssr_trace_frag_yrsh.h"
#include "scene/ssr_trace_atlas_frag_yrsh.h"
#include "scene/ssr_temporal_frag_yrsh.h"
#include "scene/ssr_resolve_frag_yrsh.h"

#include <cmath>

namespace yr {
    ScreenSpaceReflection::ScreenSpaceReflection() {
        for (uint32_t i = 0; i < 3; ++i) {
            stages[i].owner = this;
            stages[i].stage = i;
        }
    }

    // 안의 패스 노드(stages)는 이 노드의 선행이라 그 소멸자가 연결을 끊습니다(멤버가 이 노드보다 먼저 소멸).
    ScreenSpaceReflection::~ScreenSpaceReflection() {
        if (view) { view->setScreenSpaceReflection(nullptr); }
    }

    bool ScreenSpaceReflection::create() {
        if (isCreated()) { return true; }
        if (!Graphics::supportsFormat(TextureFormat::RGBA16_FLOAT, FormatUsage::COLOR_TARGET)) {   // 머리말 "포맷"
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::FORMAT_COLOR_TARGET);
            return false;
        }
        ShaderModuleCreationOptions so;
        so.data = tonemap_vert_yrsh;
        so.size = tonemap_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        so.data = ssr_trace_frag_yrsh;
        so.size = ssr_trace_frag_yrsh_size;
        ShaderModule ts = vs ? Graphics::createShaderModule(so) : ShaderModule();
        so.data = ssr_trace_atlas_frag_yrsh;
        so.size = ssr_trace_atlas_frag_yrsh_size;
        ShaderModule tas = ts ? Graphics::createShaderModule(so) : ShaderModule();
        so.data = ssr_temporal_frag_yrsh;
        so.size = ssr_temporal_frag_yrsh_size;
        ShaderModule ms = tas ? Graphics::createShaderModule(so) : ShaderModule();
        so.data = ssr_resolve_frag_yrsh;
        so.size = ssr_resolve_frag_yrsh_size;
        ShaderModule rs = ms ? Graphics::createShaderModule(so) : ShaderModule();
        PipelineCreationOptions po;
        po.vertexShader = &vs;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.targets.color[0] = TextureFormat::RGBA16_FLOAT;
        po.fragmentShader = &ts;
        Pipeline tp = rs ? Graphics::createPipeline(po) : Pipeline();
        po.fragmentShader = &tas;
        Pipeline tap = tp ? Graphics::createPipeline(po) : Pipeline();
        po.fragmentShader = &ms;
        Pipeline mp = tap ? Graphics::createPipeline(po) : Pipeline();
        po.fragmentShader = &rs;
        Pipeline rp = mp ? Graphics::createPipeline(po) : Pipeline();
        SamplerCreationOptions sa;
        sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
        sa.addressU = sa.addressV = sa.addressW = AddressMode::CLAMP_TO_EDGE;
        Sampler point = rp ? Graphics::createSampler(sa) : Sampler();
        sa.magFilter = sa.minFilter = Filter::LINEAR;
        Sampler linear = point ? Graphics::createSampler(sa) : Sampler();
        if (!linear) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ScreenSpaceReflection::create: 셰이더·파이프라인·샘플러를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        traceShader = ts;
        traceAtlasShader = tas;
        temporalShader = ms;
        resolveShader = rs;
        tracePipeline = tp;
        traceAtlasPipeline = tap;
        temporalPipeline = mp;
        pointSampler = point;
        linearSampler = linear;
        resolvePipeline = rp;   // isCreated 의 기준이라 끝에
        return true;
    }

    bool ScreenSpaceReflection::setInput(const ScreenSpaceReflectionInput& in) {
        if (!isCreated()) { YR_DEBUG_ALERT("ScreenSpaceReflection::setInput: 만들기 전"); return false; }
        if (!in.pyramid && !in.surface && !in.motion && !in.history) {
            input = in;
            release();
            return true;
        }
        if (!in.pyramid || !in.surface || !in.motion || !in.history) { YR_DEBUG_ALERT("ScreenSpaceReflection::setInput: 피라미드·표면·모션·history 중 일부만 빔"); return false; }
        if (!in.pyramid->texture() || in.pyramid->reduce() != DepthPyramidReduce::NEAREST) {
            YR_DEBUG_ALERT("ScreenSpaceReflection::setInput: 피라미드에 원본이 없거나 NEAREST 가 아님", static_cast<uint32_t>(in.pyramid->reduce()));
            return false;
        }
        if (in.surfaceLayout != ScreenSpaceReflectionSurface::SURFACE_PREPASS && in.surfaceLayout != ScreenSpaceReflectionSurface::GBUFFER) {
            YR_DEBUG_ALERT("ScreenSpaceReflection::setInput: 표면 꼴이 열거형 밖", static_cast<uint32_t>(in.surfaceLayout));
            return false;
        }
        if (in.motionChannels != TemporalAAMotion::RG && in.motionChannels != TemporalAAMotion::GB) {
            YR_DEBUG_ALERT("ScreenSpaceReflection::setInput: 모션 칸이 열거형 밖", static_cast<uint32_t>(in.motionChannels));
            return false;
        }
        const uint32_t w = in.pyramid->baseWidth(), h = in.pyramid->baseHeight();
        if (in.surface.width() != w || in.surface.height() != h || in.motion.width() != w || in.motion.height() != h) {
            YR_DEBUG_ALERT("ScreenSpaceReflection::setInput: 입력 크기가 다름", w, h);
            return false;
        }
        input = in;
        atlas = in.pyramid->layout() == DepthPyramidLayout::ATLAS;
        if (!outputTexture || w != width || h != height) {
            release();
            width = w;
            height = h;
            if (!fit()) { release(); return false; }
        }
        if (!makeSets()) { release(); return false; }
        return true;
    }

    void ScreenSpaceReflection::release() {
        setPredecessor(INTERNAL_KEY, nullptr);
        for (StageNode& s : stages) { s.node.reset(); }
        history = TemporalHistory();
        historyPasses[0] = historyPasses[1] = RenderPass();
        traceSet = ShaderResourceSet();
        temporalSets[0] = temporalSets[1] = resolveSets[0] = resolveSets[1] = ShaderResourceSet();
        outputTexture = Texture();
        width = height = halfWidth = halfHeight = 0;
        running = false;
        fresh = false;
        usedHistory = false;
    }

    bool ScreenSpaceReflection::fit() {
        halfWidth = (width + 1) / 2;
        halfHeight = (height + 1) / 2;
        RenderPassCreationOptions o;
        o.width = halfWidth;
        o.height = halfHeight;
        o.color[0].format = TextureFormat::RGBA16_FLOAT;
        o.color[0].load = LoadOp::DONT_CARE;   // 전체를 덮어 그림
        o.color[0].sampledAfter = true;        // 다음 단계(기록은 다음 프레임도)가 읽음
        RenderPass tracePass = Graphics::createRenderPass(o);
        if (!tracePass || !history.advance(o, false)) { return false; }   // 기록: 처음이라 새로 만듦(기록 없음)
        historyShape = o;
        historyPasses[0] = history.current();
        historyPasses[1] = history.previous();
        o.width = width;
        o.height = height;
        RenderPass resolvePass = Graphics::createRenderPass(o);
        if (!resolvePass) { return false; }
        const RenderPass* passes[3] = { &tracePass, &historyPasses[0], &resolvePass };
        const char* const names[3] = { "ssr.trace", "ssr.history", "ssr.resolve" };   // GPU 측정·디버거 패스 표시(spec-29 GT ⑤a)
        for (uint32_t i = 0; i < 3; ++i) {
            stages[i].node.reset(new PassGraph(*passes[i], &stages[i]));
            stages[i].node->setDebugName(names[i]);
            if (i > 0) { stages[i].node->setPredecessor(0, stages[i - 1].node.get()); }
        }
        setPredecessor(INTERNAL_KEY, stages[2].node.get());
        outputTexture = resolvePass.colorTarget(0);
        fresh = true;
        return true;
    }

    bool ScreenSpaceReflection::makeSets() {
        ShaderResourceSetCreationOptions s;
        s.set = 0;
        const Sampler* point[1] = { &pointSampler };
        const Sampler* both[2] = { &pointSampler, &linearSampler };
        const Texture pyramid = input.pyramid->texture();
        {   // 걷기: 피라미드·표면·모션·history
            const Texture* ts[4] = { &pyramid, &input.surface, &input.motion, &input.history };
            s.shader = atlas ? &traceAtlasShader : &traceShader;
            s.textures = ts;
            s.textureCount = 4;
            s.samplers = both;
            s.samplerCount = 2;
            traceSet = Graphics::createShaderResourceSet(s);
        }
        const Texture traceOut = stages[0].node->getPass().colorTarget(0);
        const Texture h0 = historyPasses[0].colorTarget(0), h1 = historyPasses[1].colorTarget(0);
        for (uint32_t k = 0; k < 2 && traceSet; ++k) {   // 시간: 걷기 결과·모션·지난 기록 / 풀기: 피라미드(수준 0)·표면·이번 기록
            const Texture* ts[3] = { &traceOut, &input.motion, k == 0 ? &h1 : &h0 };
            s.shader = &temporalShader;
            s.textures = ts;
            s.textureCount = 3;
            s.samplers = both;
            s.samplerCount = 2;
            temporalSets[k] = Graphics::createShaderResourceSet(s);
            const Texture* rs[3] = { &pyramid, &input.surface, k == 0 ? &h0 : &h1 };
            s.shader = &resolveShader;
            s.textures = rs;
            s.textureCount = 3;
            s.samplers = point;
            s.samplerCount = 1;
            resolveSets[k] = temporalSets[k] ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
            if (!resolveSets[k]) { break; }
        }
        if (!resolveSets[1]) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ScreenSpaceReflection: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        return true;
    }

    void ScreenSpaceReflection::setMaxSteps(uint32_t n) {
        if (n < 1 || n > 256) { YR_DEBUG_ALERT("ScreenSpaceReflection::setMaxSteps: 1 ~ 256 밖", n); return; }
        maxSteps = n;
    }

    void ScreenSpaceReflection::setThickness(float t) {
        if (!(t > 0.0f && std::isfinite(t))) { YR_DEBUG_ALERT("ScreenSpaceReflection::setThickness: > 0 유한이 아님"); return; }
        thickness = t;
    }

    void ScreenSpaceReflection::setRoughnessCutoff(float c) {
        if (!(c > 0.0f && c <= 1.0f)) { YR_DEBUG_ALERT("ScreenSpaceReflection::setRoughnessCutoff: 0 < c <= 1 밖"); return; }
        roughnessCutoff = c;
    }

    void ScreenSpaceReflection::setRoughnessFade(float w) {
        if (!(w >= 0.0f && w <= 1.0f)) { YR_DEBUG_ALERT("ScreenSpaceReflection::setRoughnessFade: 0 <= w <= 1 밖"); return; }
        roughnessFade = w;
    }

    void ScreenSpaceReflection::setEdgeFade(float f) {
        if (!(f > 0.0f && f <= 0.5f)) { YR_DEBUG_ALERT("ScreenSpaceReflection::setEdgeFade: 0 < f <= 0.5 밖"); return; }
        edgeFade = f;
    }

    void ScreenSpaceReflection::setTemporalBlend(float a) {
        if (!(a > 0.0f && a <= 1.0f)) { YR_DEBUG_ALERT("ScreenSpaceReflection::setTemporalBlend: 0 < a <= 1 밖"); return; }
        blend = a;
    }

    uint64_t ScreenSpaceReflection::memorySize() const {
        if (!outputTexture) { return 0; }
        return uint64_t(halfWidth) * halfHeight * 8 * 3 + uint64_t(width) * height * 8;
    }

    void ScreenSpaceReflection::update(const UniformBuffer& viewBuffer, uint32_t slot, bool cut) {
        const bool missed = running;   // 지난 갱신 뒤 실행이 돌지 않음 — 기록이 지난 프레임 것이 아님
        running = false;
        if (!isCreated() || !outputTexture || !viewBuffer) { return; }
        const ShaderModule& trace = atlas ? traceAtlasShader : traceShader;
        if (viewBuffer.get() != viewBufferHandle || trace.get() != traceShaderHandle) {   // 세트 1(보기 UBO, 동적): 걷기·풀기
            const UniformBuffer* dyn[1] = { &viewBuffer };
            const ShaderModule* shaders[2] = { &trace, &resolveShader };
            ShaderResourceSetCreationOptions s;
            s.set = 1;
            s.dynamicUniformBuffers = dyn;
            s.dynamicUniformBufferCount = 1;
            viewBufferHandle = nullptr;
            traceShaderHandle = nullptr;
            for (uint32_t i = 0; i < 2; ++i) {
                s.shader = shaders[i];
                viewSets[i] = Graphics::createShaderResourceSet(s);
                if (!viewSets[i]) {
                    if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                        YR_DEBUG_ALERT("ScreenSpaceReflection: 보기 세트를 만들지 못함", i, static_cast<uint32_t>(Graphics::lastResult()));
                    }
                    return;
                }
            }
            viewBufferHandle = viewBuffer.get();
            traceShaderHandle = trace.get();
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
        stages[1].node->setPass(history.current());
        viewSlot = slot;
        running = true;
    }

    void ScreenSpaceReflection::execute() {
        running = false;   // 안의 노드가 다 기록함
    }

    void ScreenSpaceReflection::StageNode::record(RenderPass& pass) {
        ScreenSpaceReflection& o = *owner;
        if (!o.running) { return; }
        // push.params(정점 셰이더 tonemap.vert 와 같은 블록): y = 0(회전 없음 — 오프스크린), x 는 정점 셰이더의 uv 뒤집기에만 쓰여(조각 셰이더가
        // uv 를 읽지 않음) 단계 값을 싣습니다. x·z·w 는 단계마다(셰이더 머리).
        float push[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        DrawItem d;
        if (stage != 1) {   // 보기 UBO 를 읽는 단계
            d.sets[1] = &o.viewSets[stage == 0 ? 0 : 1];
            d.dynamicIndices = &o.viewSlot;
            d.dynamicIndexCount = 1;
        }
        d.push = push;
        d.pushSize = sizeof(push);
        d.count = 3;
        if (stage == 0) {
            d.pipeline = o.atlas ? &o.traceAtlasPipeline : &o.tracePipeline;
            d.sets[0] = &o.traceSet;
            const uint32_t levels = o.input.pyramid ? o.input.pyramid->levelCount() : 1u;
            const uint32_t cutoff = uint32_t(std::ceil(o.roughnessCutoff * 511.0f));   // 걷기는 쏠지 말지만 가름(올림 — 풀기가 쓸 픽셀은 다 걸음)
            const uint32_t code = (o.maxSteps - 1u) | (o.input.surfaceLayout == ScreenSpaceReflectionSurface::GBUFFER ? 256u : 0u)
                | (o.input.motionChannels == TemporalAAMotion::GB ? 512u : 0u) | ((levels & 31u) << 10) | (cutoff << 15);
            push[0] = o.edgeFade;
            push[2] = o.thickness;
            push[3] = float(code);
        }
        else if (stage == 1) {
            d.pipeline = &o.temporalPipeline;
            d.sets[0] = &o.temporalSets[o.current];
            push[2] = o.usedHistory ? o.blend : -o.blend;
            push[3] = o.input.motionChannels == TemporalAAMotion::GB ? 1.0f : 0.0f;
        }
        else {
            d.pipeline = &o.resolvePipeline;
            d.sets[0] = &o.resolveSets[o.current];
            push[0] = o.input.surfaceLayout == ScreenSpaceReflectionSurface::GBUFFER ? 1.0f : 0.0f;
            push[2] = o.roughnessCutoff;
            push[3] = o.roughnessFade;
        }
        pass.record(d);
    }
}
