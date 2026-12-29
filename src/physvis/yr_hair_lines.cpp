// 헤어의 화면 외곽선(yr_hair_lines.h, spec-33 H5).
#include "yr_hair_lines.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "physvis/hair_lines_vert_yrsh.h"
#include "physvis/hair_lines_frag_yrsh.h"

#include <cmath>
#include <utility>

namespace yr {
    bool HairLines::create() {
        ShaderModule v = Graphics::createShaderModule({ hair_lines_vert_yrsh, hair_lines_vert_yrsh_size });
        ShaderModule f = Graphics::createShaderModule({ hair_lines_frag_yrsh, hair_lines_frag_yrsh_size });
        SamplerCreationOptions so;
        so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
        so.addressU = so.addressV = so.addressW = AddressMode::CLAMP_TO_EDGE;
        Sampler s = Graphics::createSampler(so);
        if (!v || !f || !s) { YR_DEBUG_ALERT("HairLines::create", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        vertex = std::move(v);
        fragment = std::move(f);
        point = std::move(s);
        pipelines.clear();
        return true;
    }

    bool HairLines::resize(HairBatch* batch, uint32_t w, uint32_t h, uint32_t g) {
        if (!fragment || !batch) { YR_DEBUG_ALERT("HairLines::resize: create 전이거나 헤어가 없음"); return false; }
        if (stage && batch == hair && w == width && h == height) { group = g; return true; }
        RenderPassCreationOptions po;
        po.width = w;
        po.height = h;
        po.color[0].format = TextureFormat::RGBA8_UNORM;
        po.color[0].sampledAfter = true;
        po.depth.format = TextureFormat::D32_FLOAT;
        po.depth.store = StoreOp::STORE;
        po.depth.sampledAfter = true;
        RenderPass pass = Graphics::createRenderPass(po);
        if (!pass) { YR_DEBUG_ALERT("HairLines::resize: 타깃", w, h, unsigned(Graphics::lastResult())); return false; }
        const Texture id = pass.colorTarget(0), depth = pass.depthTarget();
        const Texture* textures[2] = { &id, &depth };
        const Sampler* samplers[1] = { &point };
        ShaderResourceSetCreationOptions so;
        so.shader = &fragment;
        so.textures = textures;
        so.textureCount = 2;
        so.samplers = samplers;
        so.samplerCount = 1;
        ShaderResourceSet made = Graphics::createShaderResourceSet(so);
        if (!made) { YR_DEBUG_ALERT("HairLines::resize: 세트", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        if (stage) { stage->setPass(std::move(pass)); }
        else {
            stage = UniquePtr<PassGraph>(new PassGraph(std::move(pass), this));
            stage->setDebugName("hair_lines");
        }
        stage->setPredecessor(0, batch);
        set = std::move(made);
        hair = batch;
        width = w;
        height = h;
        group = g;
        return true;
    }

    void HairLines::record(RenderPass& pass) { hair->drawIds(pass, group); }

    void HairLines::draw(RenderPass& pass, const HairView& view, HairSide side) {
        if (!stage || !(view.outlineWidth > 0.0f)) { return; }
        if (pass.width() != width || pass.height() != height) { YR_DEBUG_ALERT("HairLines::draw: 장면과 크기가 다름", pass.width(), pass.height(), width, height); return; }
        const TargetLayout layout = pass.targetLayout();
        if (layout.depthStencil == TextureFormat::NONE) { YR_DEBUG_ALERT("HairLines::draw: 깊이 타깃이 없는 패스"); return; }
        size_t at = 0;
        while (at < pipelines.size() && !(pipelines[at].layout == layout)) { ++at; }
        if (at == pipelines.size()) {
            PipelineCreationOptions po;
            po.vertexShader = &vertex;
            po.fragmentShader = &fragment;
            po.cullMode = Culling::NONE;
            po.depthStencil.depthTest = true;
            po.targets = layout;
            Made made;
            made.layout = layout;
            made.pipeline = Graphics::createPipeline(po);
            if (!made.pipeline) { YR_DEBUG_ALERT("HairLines::draw: 파이프라인", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); }
            pipelines.pushBack(std::move(made));   // 실패해도 넣어 매 프레임 다시 만들지 않음
        }
        if (!pipelines[at].pipeline) { return; }
        const ClipConvention clip = pass.clipConvention();
        vec3 color = HairBatch::outlineColor(view);
        if (layout.color[0] == TextureFormat::RGBA8_SRGB || layout.color[0] == TextureFormat::BGRA8_SRGB) {
            float* const c[3] = { &color.x, &color.y, &color.z };
            for (float* one : c) { *one = *one <= 0.04045f ? *one / 12.92f : std::pow((*one + 0.055f) / 1.055f, 2.4f); }
        }
        const float push[8] = {
            clip == ClipConvention::STANDARD || clip == ClipConvention::Z_MINUS1 ? 1.0f : 0.0f, float(uint32_t(side)), view.outlineDepth, view.nearPlane,
            color.x, color.y, color.z, view.outlineWidth,
        };
        DrawItem item;
        item.pipeline = &pipelines[at].pipeline;
        item.sets[0] = &set;
        item.count = 3;
        item.push = push;
        item.pushSize = sizeof(push);
        pass.record(item);
    }
}
