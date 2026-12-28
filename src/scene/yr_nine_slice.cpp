#include "yr_nine_slice.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"

#include "../core/yr_algorithm.h"
#include <cmath>
#include <cstring>

namespace yr {
    bool NineSliceMaterial::create(const SpritePipeline& pipeline, SpriteMode mode_) {
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("NineSliceMaterial::create: 만들지 않은 SpritePipeline"); return false; }
        if (mode_ != SpriteMode::SOLID && mode_ != SpriteMode::BLENDED && mode_ != SpriteMode::LIT && mode_ != SpriteMode::PMA) {
            YR_DEBUG_ALERT("NineSliceMaterial::create: 모르는 모드", static_cast<uint32_t>(mode_));
            return false;
        }
#if !defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        if (mode_ == SpriteMode::LIT) { LOGWARN("[sprite] NineSliceMaterial: LIT is not built (YERM_LIGHT2D is OFF)"); return false; }
#endif
        if (mode_ == SpriteMode::LIT && maskOn) { YR_DEBUG_ALERT("NineSliceMaterial::create: LIT 는 마스크와 함께 쓰지 않음(먼저 setMask(nullptr))"); return false; }
        UniformBuffer ub = colorBuffer;
        if (!ub) {
            UniformBufferCreationOptions uo;
            uo.size = sizeof(Block);   // 마스크 칸까지(보통 판은 앞 color 만 읽음)
            uo.initialData = &block;
            ub = Graphics::createUniformBuffer(uo);
            if (!ub) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("NineSliceMaterial::create: 색 버퍼를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }
        // 새 상태로 세트·조리법을 만들고, 실패하면 이전 상태로 되돌림.
        const UniformBuffer prevBuffer = colorBuffer;
        const SpriteMode prevMode = mode;
        const ScenePass prevKind = kind;
        colorBuffer = ub;
        mode = mode_;
        kind = mode_ == SpriteMode::LIT ? pipeline.gbuffer() : pipeline.pass();
        white = pipeline.white;
        defaultSampler = pipeline.defaultSampler;
        shaders = pipeline.shaders;
        ShaderResourceSet s;
        if (!makeSet(&s) || !applyPass()) {
            colorBuffer = prevBuffer;
            mode = prevMode;
            kind = prevKind;
            return false;
        }
        if (prevKind.isValid() && prevKind != kind) { clearPass(prevKind); }   // 모드가 종류를 바꿈(LIT ↔ 보통)
        setSet(s);
        return true;
    }

    bool NineSliceMaterial::makeSet(ShaderResourceSet* out) const {
        const UniformBuffer* ubs[1] = { &colorBuffer };
        const Texture* base = texture ? &texture : &white;
        const bool lit = mode == SpriteMode::LIT, pma = mode == SpriteMode::PMA;
        const Texture* ts[4] = { base, &maskTexture, &white, &white };
        if (lit) {   // 색, 법선, 높이, 스페큘러(없는 칸은 흰 텍스처 — 블록의 있음 표시로 거름)
            for (uint32_t i = 0; i < 3; ++i) { ts[1 + i] = litTextures[i] ? &litTextures[i] : &white; }
        }
        // 마스크 판은 샘플러 하나를 색·마스크가 나눔(yr_mask2d.h "샘플러"): 색 쪽 샘플러, 없으면 기본 옵션 샘플러.
        const Sampler* ss[1] = { sampler ? &sampler : &defaultSampler };
        ShaderResourceSetCreationOptions o;
        o.shader = &shaders->get(lit ? detail::SpriteShader::SPRITE_LIT_FRAG : pma ? (maskOn ? detail::SpriteShader::SPRITE_PMA_MASK_FRAG : detail::SpriteShader::SPRITE_PMA_FRAG) : maskOn ? detail::SpriteShader::SPRITE_MASK_FRAG : detail::SpriteShader::SPRITE_FRAG);
        o.set = 2;
        o.uniformBuffers = ubs;
        o.uniformBufferCount = 1;
        o.textures = ts;
        o.textureCount = lit ? 4 : maskOn ? 2 : 1;
        o.samplers = ss;
        o.samplerCount = (lit || maskOn) ? 1 : (sampler ? 1 : 0);   // 보통 판에서 없으면 텍스처의 기본 샘플러
        *out = Graphics::createShaderResourceSet(o);
        if (!*out) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("NineSliceMaterial: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        return true;
    }

    bool NineSliceMaterial::applyPass() {
        // 인스턴스 꼴(NineSliceBatch::update 가 쓰는 것): 위치·크기·기준점·(cos, sin)·uv·안쪽 uv·여백·색.
        const VertexAttribute attributes[8] = {
            { 0, 0, 2, VertexType::F32, false },
            { 1, 8, 2, VertexType::F32, false },
            { 2, 16, 2, VertexType::F32, false },
            { 3, 24, 2, VertexType::F32, false },
            { 4, 32, 4, VertexType::F32, false },
            { 5, 48, 4, VertexType::F32, false },
            { 6, 64, 4, VertexType::F32, false },
            { 7, 80, 4, VertexType::U8, true },
        };
        PipelineCreationOptions po;
        po.instanceAttributes = attributes;
        po.instanceAttributeCount = 8;
        po.instanceStride = NineSliceBatch::INSTANCE_STRIDE;
        po.topology = Topology::TRIANGLE_LIST;
        const bool lit = mode == SpriteMode::LIT, pma = mode == SpriteMode::PMA;
        po.vertexShader = &shaders->get(lit ? detail::SpriteShader::NINE_SLICE_LIT_VERT : maskOn ? detail::SpriteShader::NINE_SLICE_MASK_VERT : detail::SpriteShader::NINE_SLICE_VERT);
        po.fragmentShader = &shaders->get(lit ? detail::SpriteShader::SPRITE_LIT_FRAG : pma ? (maskOn ? detail::SpriteShader::SPRITE_PMA_MASK_FRAG : detail::SpriteShader::SPRITE_PMA_FRAG) : maskOn ? detail::SpriteShader::SPRITE_MASK_FRAG : detail::SpriteShader::SPRITE_FRAG);
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.alphaBlend[0] = mode == SpriteMode::BLENDED ? AlphaBlend::normal() : pma ? AlphaBlend::pma() : AlphaBlend::overwrite();
        po.alphaBlend[1] = AlphaBlend::overwrite();   // LIT 의 G 버퍼 칸 1·2
        po.alphaBlend[2] = AlphaBlend::overwrite();
        return setPass(kind, po);
    }

    bool NineSliceMaterial::setColor(const vec4& c) {
        block.color = c;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool NineSliceMaterial::setTexture(const Texture* texture_, const Sampler* sampler_) {
        texture = texture_ ? *texture_ : Texture();
        sampler = sampler_ ? *sampler_ : Sampler();
        if (!colorBuffer) { return true; }
        ShaderResourceSet s;
        if (!makeSet(&s)) { return false; }
        setSet(s);
        return true;
    }

    bool NineSliceMaterial::setLightTextures(const Texture* normal, const Texture* height, const Texture* specular) {
        litTextures[0] = normal ? *normal : Texture();
        litTextures[1] = height ? *height : Texture();
        litTextures[2] = specular ? *specular : Texture();
        block.lit[0].z = height ? 1.0f : 0.0f;
        block.lit[0].w = normal ? 1.0f : 0.0f;
        if (!colorBuffer) { return true; }
        if (!colorBuffer.update(&block)) { return false; }
        if (mode != SpriteMode::LIT) { return true; }
        ShaderResourceSet s;
        if (!makeSet(&s)) { return false; }
        setSet(s);
        return true;
    }

    bool NineSliceMaterial::setHeight(float base, float scale) {
        if (!std::isfinite(base) || !std::isfinite(scale)) { YR_DEBUG_ALERT("NineSliceMaterial::setHeight: 유한하지 않음"); return false; }
        block.lit[0].x = base;
        block.lit[0].y = scale;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool NineSliceMaterial::setSpecular(float roughness, float intensity) {
        if (!(roughness >= 0.0f && roughness <= 1.0f && intensity >= 0.0f && intensity <= 1.0f)) {
            YR_DEBUG_ALERT("NineSliceMaterial::setSpecular: 0~1 밖");
            return false;
        }
        block.lit[1].x = roughness;
        block.lit[1].y = intensity;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool NineSliceMaterial::setMask(const Mask2D* m) {
        if (m && !m->isValid()) { YR_DEBUG_ALERT("NineSliceMaterial::setMask: 맞지 않는 마스크"); return false; }
        if (m && mode == SpriteMode::LIT) { YR_DEBUG_ALERT("NineSliceMaterial::setMask: LIT 는 마스크와 함께 쓰지 않음"); return false; }
        const bool was = maskOn;
        if (m) {
            maskTexture = *m->texture;
            maskSampler = m->sampler ? *m->sampler : Sampler();
            mask = *m;
            mask.texture = &maskTexture;
            mask.sampler = m->sampler ? &maskSampler : nullptr;
            detail::packMask(*m, block.mask);
        }
        else {
            maskTexture = Texture();
            maskSampler = Sampler();
        }
        maskOn = m != nullptr;
        if (!colorBuffer) { return true; }
        if (m && !colorBuffer.update(&block)) { return false; }
        ShaderResourceSet s;
        if (!makeSet(&s)) { return false; }
        if (was != maskOn && !applyPass()) { return false; }
        setSet(s);
        return true;
    }

    bool NineSliceBatch::reserve(uint32_t count) {
        if (count <= instanceCapacity) { return true; }
        MeshCreationOptions mo;
        mo.vertexCount = count;
        mo.vertexStride = INSTANCE_STRIDE;
        mo.fixed = false;
        const Mesh m = Graphics::createMesh(mo);
        if (!m) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("NineSliceBatch::reserve: 메시를 만들지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = count;
        instanceCount = 0;
        localBounds = AABB2D();
        return true;
    }

    bool NineSliceBatch::update(const NineSlice* slices, uint32_t count) {
        if (count && !slices) { YR_DEBUG_ALERT("NineSliceBatch::update: nullptr", count); return false; }
        if (count > UINT32_MAX / INSTANCE_STRIDE) { YR_DEBUG_ALERT("NineSliceBatch::update: 너무 많음", count); return false; }

        // 1. 인스턴스 꼴로 옮기고 경계를 셉니다.
        staging.resize(size_t(count) * INSTANCE_STRIDE);
        AABB2D b;
        for (uint32_t i = 0; i < count; ++i) {
            const NineSlice& s = slices[i];
            const float values[20] = { s.position.x, s.position.y, s.size.x, s.size.y, s.pivot.x, s.pivot.y,
                                       std::cos(s.angle), std::sin(s.angle), s.uv.x, s.uv.y, s.uv.z, s.uv.w,
                                       s.innerUv.x, s.innerUv.y, s.innerUv.z, s.innerUv.w,
                                       s.border.x, s.border.y, s.border.z, s.border.w };
            for (float v : values) {
                if (!std::isfinite(v)) { YR_DEBUG_ALERT("NineSliceBatch::update: 유한하지 않은 값", i); return false; }
            }
            if (s.size.x < 0 || s.size.y < 0 || s.border.x < 0 || s.border.y < 0 || s.border.z < 0 || s.border.w < 0) {
                YR_DEBUG_ALERT("NineSliceBatch::update: 음수 크기·여백", i);
                return false;
            }
            uint8_t* p = staging.data() + size_t(i) * INSTANCE_STRIDE;
            std::memcpy(p, values, sizeof(values));
            const uint8_t rgba[4] = { uint8_t(s.color), uint8_t(s.color >> 8), uint8_t(s.color >> 16), uint8_t(s.color >> 24) };
            std::memcpy(p + 80, rgba, 4);
            for (uint32_t c = 0; c < 4; ++c) {
                const float dx = (float(c & 1u) - s.pivot.x) * s.size.x, dy = (float(c >> 1) - s.pivot.y) * s.size.y;
                const float x = s.position.x + values[6] * dx - values[7] * dy;
                const float y = s.position.y + values[7] * dx + values[6] * dy;
                b.min.x = yr::min(b.min.x, x); b.min.y = yr::min(b.min.y, y);
                b.max.x = yr::max(b.max.x, x); b.max.y = yr::max(b.max.y, y);
            }
        }

        // 2. 메시: 용량 안이면 갱신, 넘치면 두 배로 새로.
        Mesh m = instances;
        uint32_t cap = instanceCapacity;
        if (count > cap || !m) {   // 빈 묶음도 메시는 있어야 함
            cap = yr::max(yr::max(count, 1u), cap > UINT32_MAX / 2 ? UINT32_MAX : cap * 2);
            if (uint64_t(cap) * INSTANCE_STRIDE > UINT32_MAX) { cap = count; }
            MeshCreationOptions mo;
            mo.vertexCount = cap;
            mo.vertexStride = INSTANCE_STRIDE;
            mo.fixed = false;
            m = Graphics::createMesh(mo);
            if (!m) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("NineSliceBatch::update: 메시를 만들지 못함", cap, static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }
        static const uint8_t EMPTY[INSTANCE_STRIDE] = {};
        if (!m.update(count ? staging.data() : EMPTY, count)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("NineSliceBatch::update: 메시를 갱신하지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = cap;
        instanceCount = count;
        localBounds = b;
        return true;
    }

    SceneGeometry NineSliceBatch::geometry() const {
        SceneGeometry g;
        g.instances = instances;
        g.count = VERTICES;
        g.instanceCount = instanceCount;
        return g;
    }

    void NineSliceBatch::apply(RenderItem2DBase* item) const {
        if (!item) { YR_DEBUG_ALERT("NineSliceBatch::apply: nullptr"); return; }
        item->setGeometry(geometry());
        if (instanceCount && !localBounds.isEmpty()) { item->setLocalAABB(localBounds); }
    }

    bool NineSliceRenderer::setSlices(const NineSlice* s, uint32_t count) {
        if (!slices.update(s, count)) { return false; }
        slices.apply(&item);
        return true;
    }
}
