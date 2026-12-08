#include "yr_line_warp_blend.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"
#include "scene/line_warp_blend_vert_yrsh.h"
#include "scene/line_warp_blend_frag_yrsh.h"

#include <cmath>

namespace yr {
    namespace {
        constexpr TextureFormat FORMATS[3] = { TextureFormat::RGBA8_UNORM, TextureFormat::RGBA8_SRGB, TextureFormat::RGBA16_FLOAT };
    }

    LineWarpBlend::LineWarpBlend() {
        stage.owner = this;
    }

    // 안의 패스 노드(stage)는 이 노드의 선행이라 그 소멸자가 연결을 끊습니다.
    LineWarpBlend::~LineWarpBlend() = default;

    bool LineWarpBlend::create() {
        if (isCreated()) { return true; }
        if (!Graphics::supports(GfxFeature::STORAGE_BUFFER)) { return false; }
        ShaderModuleCreationOptions so;
        so.data = line_warp_blend_vert_yrsh;
        so.size = line_warp_blend_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        so.data = line_warp_blend_frag_yrsh;
        so.size = line_warp_blend_frag_yrsh_size;
        ShaderModule fs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        SamplerCreationOptions sa;
        sa.magFilter = sa.minFilter = Filter::LINEAR;
        sa.mipFilter = Filter::NEAREST;
        sa.addressU = sa.addressV = sa.addressW = AddressMode::CLAMP_TO_EDGE;
        Sampler linear = fs ? Graphics::createSampler(sa) : Sampler();
        const uint32_t zero[4] = { 0, 0, 0, 0 };
        StorageBufferCreationOptions eo;
        eo.size = sizeof(zero);
        eo.fixed = true;
        eo.initialData = zero;
        StorageBuffer empty = linear ? Graphics::createStorageBuffer(eo) : StorageBuffer();
        if (!empty) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("LineWarpBlend::create: 셰이더·샘플러를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        fragmentShader = fs;
        linearSampler = linear;
        emptyCover = empty;
        created = true;
        return true;
    }

    bool LineWarpBlend::setInput(const LineWarpBlendInput& in) {
        if (!isCreated()) { YR_DEBUG_ALERT("LineWarpBlend::setInput: 만들기 전"); return false; }
        if (!in.field && !in.a && !in.b) {
            input = in;
            release();
            return true;
        }
        if (!in.field || !in.a || !in.b) { YR_DEBUG_ALERT("LineWarpBlend::setInput: 장·원본 중 일부만 빔"); return false; }
        if (in.width == 0 || in.height == 0) { YR_DEBUG_ALERT("LineWarpBlend::setInput: 크기 0", in.width, in.height); return false; }
        if (in.slots == 0 || in.baseSlot >= int32_t(in.slots)) { YR_DEBUG_ALERT("LineWarpBlend::setInput: 칸 수·바탕 칸", in.slots, in.baseSlot); return false; }
        uint32_t fi = FORMAT_COUNT;
        for (uint32_t i = 0; i < FORMAT_COUNT; ++i) {
            if (FORMATS[i] == in.format) { fi = i; }
        }
        if (fi == FORMAT_COUNT) { YR_DEBUG_ALERT("LineWarpBlend::setInput: 출력 포맷이 셋 밖", static_cast<uint32_t>(in.format)); return false; }
        if (!pipelines[fi]) {
            PipelineCreationOptions po;
            po.vertexShader = &vertexShader;
            po.fragmentShader = &fragmentShader;
            po.cullMode = Culling::NONE;
            po.depthStencil.depthTest = false;
            po.depthStencil.depthWrite = false;
            po.targets.color[0] = in.format;
            pipelines[fi] = Graphics::createPipeline(po);
            if (!pipelines[fi]) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("LineWarpBlend: 파이프라인을 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                }
                release();
                return false;
            }
        }
        input = in;
        if (!outputTexture || in.width != width || in.height != height || fi != formatIndex) {
            release();
            RenderPassCreationOptions o;
            o.width = in.width;
            o.height = in.height;
            o.color[0].format = in.format;
            o.color[0].load = LoadOp::DONT_CARE;   // 전체를 덮어 그림
            o.color[0].sampledAfter = true;        // 읽는 쪽
            o.color[0].copySource = true;          // 시험·측정의 읽어 오기
            RenderPass made = Graphics::createRenderPass(o);
            if (!made) { release(); return false; }
            pass = made;
            width = in.width;
            height = in.height;
            formatIndex = fi;
            stage.node.reset(new PassGraph(pass, &stage));
            stage.node->setDebugName("line_warp_blend");   // GPU 측정·디버거 패스 표시
            setPredecessor(INTERNAL_KEY, stage.node.get());
            outputTexture = pass.colorTarget(0);
        }
        const Texture* ts[2] = { &input.a, &input.b };
        const Sampler* ss[1] = { &linearSampler };
        ShaderResourceSetCreationOptions s;
        s.shader = &fragmentShader;
        s.set = 0;
        s.textures = ts;
        s.textureCount = 2;
        s.samplers = ss;
        s.samplerCount = 1;
        textureSet = Graphics::createShaderResourceSet(s);
        const StorageBuffer* sbs[1] = { &input.field };
        ShaderResourceSetCreationOptions f;
        f.shader = &fragmentShader;
        f.set = 1;
        f.storageBuffers = sbs;
        f.storageBufferCount = 1;
        fieldSet = textureSet ? Graphics::createShaderResourceSet(f) : ShaderResourceSet();
        const StorageBuffer* cbs[1] = { input.cover ? &input.cover : &emptyCover };
        ShaderResourceSetCreationOptions c;
        c.shader = &fragmentShader;
        c.set = 2;
        c.storageBuffers = cbs;
        c.storageBufferCount = 1;
        coverSet = fieldSet ? Graphics::createShaderResourceSet(c) : ShaderResourceSet();
        if (!coverSet) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("LineWarpBlend: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            release();
            return false;
        }
        return true;
    }

    void LineWarpBlend::release() {
        setPredecessor(INTERNAL_KEY, nullptr);
        stage.node.reset();
        pass = RenderPass();
        textureSet = ShaderResourceSet();
        fieldSet = ShaderResourceSet();
        coverSet = ShaderResourceSet();
        outputTexture = Texture();
        width = height = 0;
    }

    void LineWarpBlend::setBlend(float t) {
        if (!(t >= 0.0f && t <= 1.0f)) { YR_DEBUG_ALERT("LineWarpBlend::setBlend: [0, 1] 밖"); return; }
        blend = t;
    }

    uint64_t LineWarpBlend::memorySize() const {
        if (!outputTexture) { return 0; }
        return uint64_t(width) * height * (formatIndex == 2 ? 8 : 4);
    }

    void LineWarpBlend::StageNode::record(RenderPass& target) {
        LineWarpBlend& o = *owner;
        if (!o.coverSet) { return; }
        // push(line_warp_blend.vert·frag 와 같은 블록): params z = t, w = 장 너비 / slots x = 장 높이, y = 바탕 칸, z = 칸 수, w = 덮개 있음.
        struct Push {
            float params[4];
            int32_t slots[4];
        } push = { { 0.0f, 0.0f, o.blend, float(o.width) },
                   { int32_t(o.height), o.input.baseSlot, int32_t(o.input.slots), o.input.cover ? 1 : 0 } };
        DrawItem d;
        d.pipeline = &o.pipelines[o.formatIndex];
        d.sets[0] = &o.textureSet;
        d.sets[1] = &o.fieldSet;
        d.sets[2] = &o.coverSet;
        d.push = &push;
        d.pushSize = sizeof(push);
        d.count = 3;
        target.record(d);
    }

    void lineWarpCountFolds(const float* field, uint32_t width, uint32_t height, uint32_t* foldsA, uint32_t* foldsB) noexcept {
        uint32_t fa = 0, fb = 0;
        if (field && width >= 2 && height >= 2) {
            for (uint32_t y = 0; y + 1 < height; ++y) {
                for (uint32_t x = 0; x + 1 < width; ++x) {
                    const float* c = field + (size_t(y) * width + x) * 4;
                    const float* r = c + 4;
                    const float* d = c + size_t(width) * 4;
                    for (int k = 0; k < 2; ++k) {
                        const float ux = r[2 * k] - c[2 * k], vx = r[2 * k + 1] - c[2 * k + 1];
                        const float uy = d[2 * k] - c[2 * k], vy = d[2 * k + 1] - c[2 * k + 1];
                        if (ux * vy - uy * vx <= 0.0f) {
                            if (k == 0) { ++fa; }
                            else { ++fb; }
                        }
                    }
                }
            }
        }
        if (foldsA) { *foldsA = fa; }
        if (foldsB) { *foldsB = fb; }
    }
}
