#include "yr_unlit.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"

#include "scene/unlit_vert_yrsh.h"
#include "scene/unlit_frag_yrsh.h"

namespace yr {
    bool UnlitPipeline::create() {
        if (isCreated()) { return true; }
        if (!kinds[0].isValid()) {
            const ScenePass k[PASS_COUNT] = {
                ScenePass::create(ViewSortOrder::FRONT_TO_BACK),
                ScenePass::create(ViewSortOrder::FRONT_TO_BACK),
                ScenePass::create(ViewSortOrder::BACK_TO_FRONT),
            };
            // 상한을 넘으면 create 가 이미 알림. 일부만 등록된 것은 풀 수 없으니 버림
            if (!k[0].isValid() || !k[1].isValid() || !k[2].isValid()) { return false; }
            for (uint32_t i = 0; i < PASS_COUNT; ++i) { kinds[i] = k[i]; }
        }
        ShaderModuleCreationOptions so;
        so.data = unlit_vert_yrsh;
        so.size = unlit_vert_yrsh_size;
        ShaderModule vs = Graphics::createShaderModule(so);
        so.data = unlit_frag_yrsh;
        so.size = unlit_frag_yrsh_size;
        ShaderModule fs = vs ? Graphics::createShaderModule(so) : ShaderModule();
        static const uint8_t WHITE[4] = { 255, 255, 255, 255 };
        TextureCreationOptions to;
        to.format = TextureFormat::RGBA8_UNORM;
        to.width = 1;
        to.height = 1;
        to.data = WHITE;
        Texture w = fs ? Graphics::createTexture(to) : Texture();
        if (!w) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("UnlitPipeline::create: 셰이더·텍스처를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        vertexShader = vs;
        fragmentShader = fs;
        white = w;
        return true;
    }

    bool UnlitMaterial::create(const UnlitPipeline& pipeline, UnlitMode mode_) {
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("UnlitMaterial::create: 만들지 않은 UnlitPipeline"); return false; }
        if (mode_ != UnlitMode::SOLID && mode_ != UnlitMode::BLENDED) {
            YR_DEBUG_ALERT("UnlitMaterial::create: 모르는 모드", static_cast<uint32_t>(mode_));
            return false;
        }
        UniformBuffer ub = colorBuffer;
        if (!ub) {
            UniformBufferCreationOptions uo;
            uo.size = sizeof(vec4);
            uo.initialData = &color;
            ub = Graphics::createUniformBuffer(uo);
        }
        ShaderResourceSet s;
        if (ub) {
            const UniformBuffer* ubs[1] = { &ub };
            const Texture* ts[1] = { texture ? &texture : &pipeline.white };
            const Sampler* ss[1] = { &sampler };
            ShaderResourceSetCreationOptions o;
            o.shader = &pipeline.fragmentShader;
            o.set = 2;
            o.uniformBuffers = ubs;
            o.uniformBufferCount = 1;
            o.textures = ts;
            o.textureCount = 1;
            o.samplers = ss;
            o.samplerCount = sampler ? 1 : 0;
            s = Graphics::createShaderResourceSet(o);
        }
        if (!s) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("UnlitMaterial::create: 색 버퍼·세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }

        const VertexAttribute attributes[2] = {
            { 0, 0, 3, VertexType::F32, false },
            { 1, 12, 2, VertexType::F32, false },
        };
        PipelineCreationOptions po;
        po.vertexAttributes = attributes;
        po.vertexAttributeCount = 2;
        po.vertexStride = 20;
        po.vertexShader = &pipeline.vertexShader;
        po.depthStencil.depthTest = true;
        if (mode_ == UnlitMode::SOLID) {
            po.depthStencil.comparison = CompareOp::GREATER;
            po.depthStencil.depthWrite = true;
            // 조각 셰이더가 없으므로 색을 쓰지 않음(패스의 색 타깃 수와 무관하게 모든 칸)
            for (uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) { po.colorWriteMask[i] = 0; }
            setPass(pipeline.depthPrepass(), po);
            for (uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) { po.colorWriteMask[i] = COLOR_WRITE_ALL; }
            po.fragmentShader = &pipeline.fragmentShader;
            po.depthStencil.comparison = CompareOp::EQUAL;
            po.depthStencil.depthWrite = false;
            setPass(pipeline.opaque(), po);
            clearPass(pipeline.transparent());
        }
        else {
            po.fragmentShader = &pipeline.fragmentShader;
            po.depthStencil.comparison = CompareOp::GREATER;
            po.depthStencil.depthWrite = false;
            po.alphaBlend[0] = AlphaBlend::normal();
            clearPass(pipeline.depthPrepass());
            clearPass(pipeline.opaque());
            setPass(pipeline.transparent(), po);
        }
        colorBuffer = ub;
        white = pipeline.white;
        shader = pipeline.fragmentShader;
        mode = mode_;
        setSet(s);
        return true;
    }

    bool UnlitMaterial::setColor(const vec4& c) {
        color = c;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&color);
    }

    bool UnlitMaterial::setTexture(const Texture* texture_, const Sampler* sampler_) {
        texture = texture_ ? *texture_ : Texture();
        sampler = sampler_ ? *sampler_ : Sampler();
        if (!colorBuffer) { return true; }
        const UniformBuffer* ubs[1] = { &colorBuffer };
        const Texture* ts[1] = { texture ? &texture : &white };
        const Sampler* ss[1] = { &sampler };
        ShaderResourceSetCreationOptions o;
        o.shader = &shader;
        o.set = 2;
        o.uniformBuffers = ubs;
        o.uniformBufferCount = 1;
        o.textures = ts;
        o.textureCount = 1;
        o.samplers = ss;
        o.samplerCount = sampler ? 1 : 0;
        const ShaderResourceSet s = Graphics::createShaderResourceSet(o);
        if (!s) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("UnlitMaterial::setTexture: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        setSet(s);
        return true;
    }
}
