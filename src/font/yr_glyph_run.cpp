#include "yr_glyph_run.h"
#include "../core/yr_log.h"

#include "../core/yr_algorithm.h"
#include <cmath>
#include <cstring>

namespace yr {
    bool GlyphMaterial::create(const SpritePipeline& pipeline, const Font& font, uint32_t page) {
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("GlyphMaterial::create: 만들지 않은 SpritePipeline"); return false; }
        if (!font.isCreated() || page >= font.pageCount()) { YR_DEBUG_ALERT("GlyphMaterial::create: 범위 밖 페이지", page); return false; }
        uint32_t strikeIndex = FONT_NO_STRIKE;
        for (uint32_t s = 0; s < font.strikeCount() && strikeIndex == FONT_NO_STRIKE; ++s) {
            const FontStrike& st = font.strike(s);
            if (page >= st.firstPage && page - st.firstPage < st.pageCount) { strikeIndex = s; }
        }
        if (strikeIndex == FONT_NO_STRIKE) { YR_DEBUG_ALERT("GlyphMaterial::create: 페이지가 속한 굽기가 없음", page); return false; }
        const FontStrike& strike = font.strike(strikeIndex);
        if (strike.mode != FontStrikeMode::BITMAP && strike.mode != FontStrikeMode::SDF) {
            YR_DEBUG_ALERT("GlyphMaterial::create: 모르는 굽기 모드", static_cast<uint32_t>(strike.mode));
            return false;
        }
        const bool sdf = strike.mode == FontStrikeMode::SDF;
        const Texture tex = font.page(page);
        const ShaderModule& fragment = pipeline.shaders->get(sdf ? (maskOn ? detail::SpriteShader::GLYPH_SDF_MASK_FRAG : detail::SpriteShader::GLYPH_SDF_FRAG)
                                                                 : (maskOn ? detail::SpriteShader::GLYPH_BITMAP_MASK_FRAG : detail::SpriteShader::GLYPH_BITMAP_FRAG));
        Params p = params;
        p.values = vec4(sdf ? strike.sdfOnEdge : 0.0f, 0.0f, 0.0f, 0.0f);

        // 버퍼는 늘 새로 만듭니다(실패하면 이전 세트가 가리키는 버퍼의 경계 값이 바뀌지 않게).
        UniformBufferCreationOptions uo;
        uo.size = sizeof(Params);
        uo.initialData = &p;
        const UniformBuffer ub = Graphics::createUniformBuffer(uo);
        ShaderResourceSet s;
        defaultSampler = pipeline.defaultSampler;
        if (ub && tex) { makeSet(ub, tex, fragment, &s); }
        if (!s) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("GlyphMaterial::create: 버퍼·세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }

        // 인스턴스 꼴(GlyphRun::update 가 쓰는 것): 사각형·uv·색·표시(x = 돌림).
        const VertexAttribute attributes[4] = {
            { 0, 0, 4, VertexType::F32, false },
            { 1, 16, 4, VertexType::F32, false },
            { 2, 32, 4, VertexType::U8, true },
            { 3, 36, 4, VertexType::U8, true },
        };
        const bool snap_ = !sdf;
        PipelineCreationOptions po;
        po.instanceAttributes = attributes;
        po.instanceAttributeCount = 4;
        po.instanceStride = GlyphRun::INSTANCE_STRIDE;
        po.vertexShader = &pipeline.shaders->get(maskOn ? (snap_ ? detail::SpriteShader::GLYPH_SNAP_MASK_VERT : detail::SpriteShader::GLYPH_MASK_VERT)
                                                        : (snap_ ? detail::SpriteShader::GLYPH_SNAP_VERT : detail::SpriteShader::GLYPH_VERT));
        po.fragmentShader = &fragment;
        po.topology = Topology::TRIANGLE_STRIP;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.alphaBlend[0] = AlphaBlend::normal();
        if (!setPass(pipeline.pass(), po)) { return false; }
        params = p;
        kind = pipeline.pass();
        shaders = pipeline.shaders;
        pageTexture = tex;
        paramBuffer = ub;
        mode = strike.mode;
        snap = snap_;
        setSet(s);
        return true;
    }

    bool GlyphMaterial::setColor(const vec4& c) {
        params.color = c;
        if (!paramBuffer) { return true; }
        return paramBuffer.update(&params);
    }

    bool GlyphMaterial::setSnap(bool on) {
        if (!paramBuffer) { YR_DEBUG_ALERT("GlyphMaterial::setSnap: 만들기 전"); return false; }
        if (on == snap) { return true; }
        if (!applyPass(on)) { return false; }
        snap = on;
        return true;
    }

    bool GlyphMaterial::applyPass(bool snapOn) {
        const VertexAttribute attributes[4] = {
            { 0, 0, 4, VertexType::F32, false },
            { 1, 16, 4, VertexType::F32, false },
            { 2, 32, 4, VertexType::U8, true },
            { 3, 36, 4, VertexType::U8, true },
        };
        PipelineCreationOptions po;
        po.instanceAttributes = attributes;
        po.instanceAttributeCount = 4;
        po.instanceStride = GlyphRun::INSTANCE_STRIDE;
        const bool sdf = mode == FontStrikeMode::SDF;
        po.vertexShader = &shaders->get(maskOn ? (snapOn ? detail::SpriteShader::GLYPH_SNAP_MASK_VERT : detail::SpriteShader::GLYPH_MASK_VERT)
                                               : (snapOn ? detail::SpriteShader::GLYPH_SNAP_VERT : detail::SpriteShader::GLYPH_VERT));
        po.fragmentShader = &shaders->get(sdf ? (maskOn ? detail::SpriteShader::GLYPH_SDF_MASK_FRAG : detail::SpriteShader::GLYPH_SDF_FRAG)
                                              : (maskOn ? detail::SpriteShader::GLYPH_BITMAP_MASK_FRAG : detail::SpriteShader::GLYPH_BITMAP_FRAG));
        po.topology = Topology::TRIANGLE_STRIP;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.alphaBlend[0] = AlphaBlend::normal();
        return setPass(kind, po);
    }

    bool GlyphMaterial::makeSet(const UniformBuffer& ub, const Texture& page, const ShaderModule& frag, ShaderResourceSet* out) const {
        const UniformBuffer* ubs[1] = { &ub };
        const Texture* ts[2] = { &page, &maskTexture };
        const Sampler* ss[1] = { &defaultSampler };   // 마스크 판: 페이지·마스크가 나눔(LINEAR — 페이지 기본과 같음)
        ShaderResourceSetCreationOptions o;
        o.shader = &frag;
        o.set = 2;
        o.uniformBuffers = ubs;
        o.uniformBufferCount = 1;
        o.textures = ts;
        o.textureCount = maskOn ? 2 : 1;
        o.samplers = ss;
        o.samplerCount = maskOn ? 1 : 0;   // 보통 판은 페이지의 기본 샘플러(LINEAR)
        *out = Graphics::createShaderResourceSet(o);
        return static_cast<bool>(*out);
    }

    bool GlyphMaterial::setMask(const Mask2D* m) {
        if (m && !m->isValid()) { YR_DEBUG_ALERT("GlyphMaterial::setMask: 맞지 않는 마스크"); return false; }
        const bool was = maskOn;
        if (m) {
            maskTexture = *m->texture;
            maskSampler = m->sampler ? *m->sampler : Sampler();
            mask = *m;
            mask.texture = &maskTexture;
            mask.sampler = m->sampler ? &maskSampler : nullptr;
            detail::packMask(*m, params.mask);
        }
        else {
            maskTexture = Texture();
            maskSampler = Sampler();
        }
        maskOn = m != nullptr;
        if (!paramBuffer) { return true; }
        if (m && !paramBuffer.update(&params)) { return false; }
        ShaderResourceSet s;
        const bool sdf = mode == FontStrikeMode::SDF;
        const ShaderModule& fragment = shaders->get(sdf ? (maskOn ? detail::SpriteShader::GLYPH_SDF_MASK_FRAG : detail::SpriteShader::GLYPH_SDF_FRAG)
                                                        : (maskOn ? detail::SpriteShader::GLYPH_BITMAP_MASK_FRAG : detail::SpriteShader::GLYPH_BITMAP_FRAG));
        if (!makeSet(paramBuffer, pageTexture, fragment, &s)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("GlyphMaterial::setMask: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        if (was != maskOn && !applyPass(snap)) { return false; }
        setSet(s);
        return true;
    }

    bool GlyphRun::reserve(uint32_t count) {
        if (count <= instanceCapacity) { return true; }
        MeshCreationOptions mo;
        mo.vertexCount = count;
        mo.vertexStride = INSTANCE_STRIDE;
        mo.fixed = false;
        const Mesh m = Graphics::createMesh(mo);
        if (!m) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("GlyphRun::reserve: 메시를 만들지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = count;
        instanceCount = 0;
        localBounds = AABB2D();
        return true;
    }

    bool GlyphRun::update(const TextLayout& layout, uint16_t font, uint16_t page, const uint32_t* colors, uint32_t color) {
        const Array<GlyphQuad>& quads = layout.quads();
        if (quads.size() > UINT32_MAX / INSTANCE_STRIDE) { YR_DEBUG_ALERT("GlyphRun::update: 너무 많음", uint64_t(quads.size())); return false; }

        // 1. 고른 사각형을 인스턴스 꼴로 옮기고 경계를 셉니다(배치 결과는 유한함).
        uint32_t count = 0;
        for (const GlyphQuad& q : quads) { count += q.font == font && q.page == page ? 1u : 0u; }
        staging.resize(size_t(count) * INSTANCE_STRIDE);   // 들고 다시 씀(갱신마다 할당하지 않게)
        AABB2D b;
        uint32_t n = 0;
        for (size_t i = 0; i < quads.size(); ++i) {
            const GlyphQuad& q = quads[i];
            if (q.font != font || q.page != page) { continue; }
            uint8_t* p = staging.data() + size_t(n) * INSTANCE_STRIDE;
            const float values[8] = { q.x, q.y, q.width, q.height, q.u0, q.v0, q.u1, q.v1 };
            std::memcpy(p, values, sizeof(values));
            const uint32_t c = colors ? colors[i] : color;
            const uint8_t bytes[8] = { uint8_t(c), uint8_t(c >> 8), uint8_t(c >> 16), uint8_t(c >> 24), uint8_t(q.rotated ? 255 : 0), 0, 0, 0 };
            std::memcpy(p + 32, bytes, sizeof(bytes));
            b.min.x = yr::min(b.min.x, yr::min(q.x, q.x + q.width));
            b.min.y = yr::min(b.min.y, yr::min(q.y, q.y + q.height));
            b.max.x = yr::max(b.max.x, yr::max(q.x, q.x + q.width));
            b.max.y = yr::max(b.max.y, yr::max(q.y, q.y + q.height));
            ++n;
        }

        // 2. 메시: 용량 안이면 갱신, 넘치면 두 배로 새로.
        Mesh m = instances;
        uint32_t cap = instanceCapacity;
        if (count > cap || !m) {   // 빈 줄도 메시는 있어야 함(인스턴스 메시 없이 인스턴스 0 이면 그리기가 알림)
            cap = yr::max(yr::max(count, 1u), cap > UINT32_MAX / 2 ? UINT32_MAX : cap * 2);
            if (uint64_t(cap) * INSTANCE_STRIDE > UINT32_MAX) { cap = count; }
            MeshCreationOptions mo;
            mo.vertexCount = cap;
            mo.vertexStride = INSTANCE_STRIDE;
            mo.fixed = false;
            m = Graphics::createMesh(mo);
            if (!m) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("GlyphRun::update: 메시를 만들지 못함", cap, static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }
        static const uint8_t EMPTY[INSTANCE_STRIDE] = {};
        if (!m.update(count ? staging.data() : EMPTY, count)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("GlyphRun::update: 메시를 갱신하지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = cap;
        instanceCount = count;
        localBounds = b;
        return true;
    }

    SceneGeometry GlyphRun::geometry() const {
        SceneGeometry g;
        g.instances = instances;
        g.count = 4;
        g.instanceCount = instanceCount;
        return g;
    }

    void GlyphRun::apply(RenderItem2DBase* item) const {
        if (!item) { YR_DEBUG_ALERT("GlyphRun::apply: nullptr"); return; }
        item->setGeometry(geometry());
        if (instanceCount && !localBounds.isEmpty()) { item->setLocalAABB(localBounds); }
    }
}
