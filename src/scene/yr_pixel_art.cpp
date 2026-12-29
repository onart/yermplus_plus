// 픽셀아트로 정리(yr_pixel_art.h, spec-33 H5).
#include "yr_pixel_art.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/pixel_art_vert_yrsh.h"
#include "scene/pixel_art_frag_yrsh.h"
#include "scene/pixel_art_draw_vert_yrsh.h"
#include "scene/pixel_art_draw_frag_yrsh.h"

#include <utility>

namespace yr {
    bool PixelArt::create() {
        ShaderModule v = Graphics::createShaderModule({ pixel_art_vert_yrsh, pixel_art_vert_yrsh_size });
        ShaderModule f = Graphics::createShaderModule({ pixel_art_frag_yrsh, pixel_art_frag_yrsh_size });
        ShaderModule dv = Graphics::createShaderModule({ pixel_art_draw_vert_yrsh, pixel_art_draw_vert_yrsh_size });
        ShaderModule df = Graphics::createShaderModule({ pixel_art_draw_frag_yrsh, pixel_art_draw_frag_yrsh_size });
        PipelineCreationOptions po;
        po.vertexShader = &v;
        po.fragmentShader = &f;
        po.cullMode = Culling::NONE;
        po.targets.color[0] = TextureFormat::RGBA8_UNORM;
        Pipeline p = v && f ? Graphics::createPipeline(po) : Pipeline();
        SamplerCreationOptions so;
        so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
        so.addressU = so.addressV = so.addressW = AddressMode::CLAMP_TO_EDGE;
        Sampler s = Graphics::createSampler(so);
        UniformBufferCreationOptions uo;
        uo.size = sizeof(palette);
        UniformBuffer u = Graphics::createUniformBuffer(uo);
        if (!p || !dv || !df || !s || !u) { YR_DEBUG_ALERT("PixelArt::create", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        vertex = std::move(v);
        fragment = std::move(f);
        drawVertex = std::move(dv);
        drawFragment = std::move(df);
        pipeline = std::move(p);
        point = std::move(s);
        colors = std::move(u);
        pipelines.clear();
        return colors.update(palette);
    }

    bool PixelArt::resize(uint32_t w, uint32_t h, uint32_t n, PassRecorder* scene, const vec4& clear) {
        if (!pipeline || !w || !h || n < 1 || n > MAX_SAMPLES) { YR_DEBUG_ALERT("PixelArt::resize: create 전이거나 크기", w, h, n); return false; }
        if (stage && w == width && h == height && n == samples) { sourceStage->setRecorder(scene); return true; }
        RenderPassCreationOptions po;
        po.width = w * n;
        po.height = h * n;
        po.color[0].format = TextureFormat::RGBA8_UNORM;
        po.color[0].sampledAfter = true;
        const float to[4] = { clear.x, clear.y, clear.z, clear.w };
        for (uint32_t i = 0; i < 4; ++i) { po.color[0].clear[i] = to[i]; }
        po.depth.format = TextureFormat::D32_FLOAT;
        RenderPass from = Graphics::createRenderPass(po);
        RenderPassCreationOptions ro;
        ro.width = w;
        ro.height = h;
        ro.color[0].format = TextureFormat::RGBA8_UNORM;
        ro.color[0].load = LoadOp::DONT_CARE;   // 전체를 덮어 그림
        ro.color[0].sampledAfter = true;
        RenderPass made[2] = { Graphics::createRenderPass(ro), Graphics::createRenderPass(ro) };
        if (!from || !made[0] || !made[1]) { YR_DEBUG_ALERT("PixelArt::resize: 타깃", w, h, n, unsigned(Graphics::lastResult())); return false; }
        const Texture big = from.colorTarget(0), small[2] = { made[0].colorTarget(0), made[1].colorTarget(0) };
        const Sampler* samplers[1] = { &point };
        const UniformBuffer* buffers[1] = { &colors };
        ShaderResourceSet read[2], show[2];
        for (uint32_t i = 0; i < 2; ++i) {
            const Texture* textures[2] = { &big, &small[i ^ 1u] };
            ShaderResourceSetCreationOptions so;
            so.shader = &fragment;
            so.uniformBuffers = buffers;
            so.uniformBufferCount = 1;
            so.textures = textures;
            so.textureCount = 2;
            so.samplers = samplers;
            so.samplerCount = 1;
            read[i] = Graphics::createShaderResourceSet(so);
            const Texture* own[1] = { &small[i] };
            ShaderResourceSetCreationOptions dso;
            dso.shader = &drawFragment;
            dso.textures = own;
            dso.textureCount = 1;
            dso.samplers = samplers;
            dso.samplerCount = 1;
            show[i] = Graphics::createShaderResourceSet(dso);
            if (!read[i] || !show[i]) { YR_DEBUG_ALERT("PixelArt::resize: 세트", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
        }
        if (stage) {
            sourceStage->setPass(std::move(from));
            sourceStage->setRecorder(scene);
            stage->setPass(made[0]);
        }
        else {
            sourceStage = makeUnique<PassGraph>(std::move(from), scene);
            sourceStage->setDebugName("pixel_art_source");
            stage = makeUnique<PassGraph>(made[0], this);
            stage->setDebugName("pixel_art");
            stage->setPredecessor(0, sourceStage.get());
        }
        for (uint32_t i = 0; i < 2; ++i) {
            sets[i] = std::move(read[i]);
            drawSets[i] = std::move(show[i]);
            passes[i] = std::move(made[i]);
            results[i] = small[i];
        }
        index = 0;
        drawn = previousValid = false;
        width = w;
        height = h;
        samples = n;
        return true;
    }

    void PixelArt::setPalette(const vec3* list, uint32_t count) {
        if (count > MAX_PALETTE || (count && !list)) { YR_DEBUG_ALERT("PixelArt::setPalette: 색 수", count); return; }
        bool same = count == paletteCount;
        for (uint32_t i = 0; i < count; ++i) {
            const vec4 c(list[i], 1.0f);
            same = same && palette[i] == c;
            palette[i] = c;
        }
        paletteCount = count;
        if (!same && colors && !colors.update(palette)) { YR_DEBUG_ALERT("PixelArt::setPalette: 올리기", unsigned(Graphics::lastResult())); }
    }

    void PixelArt::setLevels(uint32_t n) {
        if (n == 1 || n > 256) { YR_DEBUG_ALERT("PixelArt::setLevels", n); return; }
        levels = n;
    }

    void PixelArt::advance(bool cut) {
        if (!stage) { return; }
        if (drawn) {
            index ^= 1u;
            stage->setPass(passes[index]);
            previousValid = true;
            drawn = false;
        }
        if (cut) { previousValid = false; }
    }

    void PixelArt::record(RenderPass& pass) {
        if (!sets[index]) { return; }
        drawn = true;
        // 지난 결과의 색에 더 줄 표. 0 이면 셰이더가 지난 결과를 읽지 않음.
        const int32_t extra = previousValid ? int32_t(stability * float(samples * samples) + 0.5f) : 0;
        const int32_t push[4] = { int32_t(samples), int32_t(paletteCount), int32_t(levels), extra };
        DrawItem item;
        item.pipeline = &pipeline;
        item.sets[0] = &sets[index];
        item.count = 3;
        item.push = push;
        item.pushSize = sizeof(push);
        pass.record(item);
    }

    void PixelArt::draw(RenderPass& pass, float x, float y, float w, float h) {
        if (!drawSets[index]) { return; }
        const TargetLayout layout = pass.targetLayout();
        size_t at = 0;
        while (at < pipelines.size() && !(pipelines[at].layout == layout)) { ++at; }
        if (at == pipelines.size()) {
            PipelineCreationOptions po;
            po.vertexShader = &drawVertex;
            po.fragmentShader = &drawFragment;
            po.cullMode = Culling::NONE;
            po.targets = layout;
            Made made;
            made.layout = layout;
            made.pipeline = Graphics::createPipeline(po);
            if (!made.pipeline) { YR_DEBUG_ALERT("PixelArt::draw: 파이프라인", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); }
            pipelines.pushBack(std::move(made));   // 실패해도 넣어 매 프레임 다시 만들지 않음
        }
        if (!pipelines[at].pipeline) { return; }
        const ClipConvention clip = pass.clipConvention();
        const bool up = clip == ClipConvention::STANDARD || clip == ClipConvention::Z_MINUS1;
        const bool srgb = layout.color[0] == TextureFormat::RGBA8_SRGB || layout.color[0] == TextureFormat::BGRA8_SRGB;
        const float W = float(pass.width()), H = float(pass.height());
        const float push[8] = { x / W * 2.0f - 1.0f, y / H * 2.0f - 1.0f, w / W * 2.0f, h / H * 2.0f, up ? -1.0f : 1.0f, srgb ? 1.0f : 0.0f, 0.0f, 0.0f };
        DrawItem item;
        item.pipeline = &pipelines[at].pipeline;
        item.sets[0] = &drawSets[index];
        item.count = 6;
        item.push = push;
        item.pushSize = sizeof(push);
        pass.record(item);
    }
}
