#include "yr_sprite.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"

#include "sprite/sprite_vert_yrsh.h"
#include "sprite/sprite_frag_yrsh.h"
#include "sprite/glyph_vert_yrsh.h"
#include "sprite/glyph_snap_vert_yrsh.h"
#include "sprite/glyph_bitmap_frag_yrsh.h"
#include "sprite/glyph_sdf_frag_yrsh.h"
#include "sprite/sdf_shape_vert_yrsh.h"
#include "sprite/sdf_shape_frag_yrsh.h"
#include "sprite/polyline_vert_yrsh.h"
#include "sprite/polyline_frag_yrsh.h"
#include "sprite/polygon_vert_yrsh.h"
#include "sprite/polygon_frag_yrsh.h"
#include "sprite/nine_slice_vert_yrsh.h"
#include "sprite/tile_vert_yrsh.h"
#include "sprite/tile_frag_yrsh.h"
#include "sprite/sdf_shape_gradient_vert_yrsh.h"
#include "sprite/sdf_shape_gradient_frag_yrsh.h"
#include "sprite/polyline_gradient_vert_yrsh.h"
#include "sprite/polyline_gradient_frag_yrsh.h"
#include "sprite/polygon_gradient_vert_yrsh.h"
#include "sprite/polygon_gradient_frag_yrsh.h"
#include "sprite/sdf_shape_mask_vert_yrsh.h"
#include "sprite/sdf_shape_mask_frag_yrsh.h"
#include "sprite/sdf_shape_gradient_mask_vert_yrsh.h"
#include "sprite/sdf_shape_gradient_mask_frag_yrsh.h"
#include "sprite/polyline_mask_vert_yrsh.h"
#include "sprite/polyline_mask_frag_yrsh.h"
#include "sprite/polyline_gradient_mask_vert_yrsh.h"
#include "sprite/polyline_gradient_mask_frag_yrsh.h"
#include "sprite/polygon_mask_vert_yrsh.h"
#include "sprite/polygon_mask_frag_yrsh.h"
#include "sprite/polygon_gradient_mask_vert_yrsh.h"
#include "sprite/polygon_gradient_mask_frag_yrsh.h"
#include "sprite/sprite_mask_vert_yrsh.h"
#include "sprite/sprite_mask_frag_yrsh.h"
#include "sprite/nine_slice_mask_vert_yrsh.h"
#include "sprite/tile_mask_vert_yrsh.h"
#include "sprite/tile_mask_frag_yrsh.h"
#include "sprite/glyph_mask_vert_yrsh.h"
#include "sprite/glyph_snap_mask_vert_yrsh.h"
#include "sprite/glyph_bitmap_mask_frag_yrsh.h"
#include "sprite/glyph_sdf_mask_frag_yrsh.h"
#include "sprite/sprite_lit_vert_yrsh.h"
#include "sprite/sprite_lit_frag_yrsh.h"
#include "sprite/nine_slice_lit_vert_yrsh.h"
#include "sprite/tile_lit_vert_yrsh.h"
#include "sprite/tile_lit_frag_yrsh.h"
#include "sprite/sdf_shape_lit_frag_yrsh.h"
#include "sprite/polyline_lit_frag_yrsh.h"
#include "sprite/polygon_lit_frag_yrsh.h"

#include "../core/yr_algorithm.h"
#include <cmath>
#include <cstring>

namespace yr {
    bool SpritePipeline::create() {
        if (isCreated()) { return true; }
        if (!kind.isValid()) {
            const ScenePass k = ScenePass::create(ViewSortOrder::BACK_TO_FRONT);
            if (!k.isValid()) { return false; }   // 상한을 넘으면 create 가 이미 알림
            kind = k;
        }
        if (!gbufferKind.isValid()) {   // LIT 의 G 버퍼 종류(spec-32 HLa), 보기가 여유 띠로 넓혀 그림
            const ScenePass k = ScenePass::create(ViewSortOrder::BACK_TO_FRONT);
            if (!k.isValid()) { return false; }
            detail::markHeightMarginPass(k);
            gbufferKind = k;
        }
        constexpr uint32_t MODULES = 50;
        const struct { const uint8_t* data; size_t size; } sources[MODULES] = {
            { sprite_vert_yrsh, sprite_vert_yrsh_size },
            { sprite_frag_yrsh, sprite_frag_yrsh_size },
            { glyph_vert_yrsh, glyph_vert_yrsh_size },
            { glyph_snap_vert_yrsh, glyph_snap_vert_yrsh_size },
            { glyph_bitmap_frag_yrsh, glyph_bitmap_frag_yrsh_size },
            { glyph_sdf_frag_yrsh, glyph_sdf_frag_yrsh_size },
            { sdf_shape_vert_yrsh, sdf_shape_vert_yrsh_size },
            { sdf_shape_frag_yrsh, sdf_shape_frag_yrsh_size },
            { polyline_vert_yrsh, polyline_vert_yrsh_size },
            { polyline_frag_yrsh, polyline_frag_yrsh_size },
            { polygon_vert_yrsh, polygon_vert_yrsh_size },
            { polygon_frag_yrsh, polygon_frag_yrsh_size },
            { nine_slice_vert_yrsh, nine_slice_vert_yrsh_size },
            { tile_vert_yrsh, tile_vert_yrsh_size },
            { tile_frag_yrsh, tile_frag_yrsh_size },
            { sdf_shape_gradient_vert_yrsh, sdf_shape_gradient_vert_yrsh_size },
            { sdf_shape_gradient_frag_yrsh, sdf_shape_gradient_frag_yrsh_size },
            { polyline_gradient_vert_yrsh, polyline_gradient_vert_yrsh_size },
            { polyline_gradient_frag_yrsh, polyline_gradient_frag_yrsh_size },
            { polygon_gradient_vert_yrsh, polygon_gradient_vert_yrsh_size },
            { polygon_gradient_frag_yrsh, polygon_gradient_frag_yrsh_size },
            { sdf_shape_mask_vert_yrsh, sdf_shape_mask_vert_yrsh_size },
            { sdf_shape_mask_frag_yrsh, sdf_shape_mask_frag_yrsh_size },
            { sdf_shape_gradient_mask_vert_yrsh, sdf_shape_gradient_mask_vert_yrsh_size },
            { sdf_shape_gradient_mask_frag_yrsh, sdf_shape_gradient_mask_frag_yrsh_size },
            { polyline_mask_vert_yrsh, polyline_mask_vert_yrsh_size },
            { polyline_mask_frag_yrsh, polyline_mask_frag_yrsh_size },
            { polyline_gradient_mask_vert_yrsh, polyline_gradient_mask_vert_yrsh_size },
            { polyline_gradient_mask_frag_yrsh, polyline_gradient_mask_frag_yrsh_size },
            { polygon_mask_vert_yrsh, polygon_mask_vert_yrsh_size },
            { polygon_mask_frag_yrsh, polygon_mask_frag_yrsh_size },
            { polygon_gradient_mask_vert_yrsh, polygon_gradient_mask_vert_yrsh_size },
            { polygon_gradient_mask_frag_yrsh, polygon_gradient_mask_frag_yrsh_size },
            { sprite_mask_vert_yrsh, sprite_mask_vert_yrsh_size },
            { sprite_mask_frag_yrsh, sprite_mask_frag_yrsh_size },
            { nine_slice_mask_vert_yrsh, nine_slice_mask_vert_yrsh_size },
            { tile_mask_vert_yrsh, tile_mask_vert_yrsh_size },
            { tile_mask_frag_yrsh, tile_mask_frag_yrsh_size },
            { glyph_mask_vert_yrsh, glyph_mask_vert_yrsh_size },
            { glyph_snap_mask_vert_yrsh, glyph_snap_mask_vert_yrsh_size },
            { glyph_bitmap_mask_frag_yrsh, glyph_bitmap_mask_frag_yrsh_size },
            { glyph_sdf_mask_frag_yrsh, glyph_sdf_mask_frag_yrsh_size },
            { sprite_lit_vert_yrsh, sprite_lit_vert_yrsh_size },
            { sprite_lit_frag_yrsh, sprite_lit_frag_yrsh_size },
            { nine_slice_lit_vert_yrsh, nine_slice_lit_vert_yrsh_size },
            { tile_lit_vert_yrsh, tile_lit_vert_yrsh_size },
            { tile_lit_frag_yrsh, tile_lit_frag_yrsh_size },
            { sdf_shape_lit_frag_yrsh, sdf_shape_lit_frag_yrsh_size },
            { polyline_lit_frag_yrsh, polyline_lit_frag_yrsh_size },
            { polygon_lit_frag_yrsh, polygon_lit_frag_yrsh_size },
        };
        ShaderModule modules[MODULES];
        bool ok = true;
        for (uint32_t i = 0; i < MODULES && ok; ++i) {
            ShaderModuleCreationOptions so;
            so.data = sources[i].data;
            so.size = sources[i].size;
            modules[i] = Graphics::createShaderModule(so);
            ok = static_cast<bool>(modules[i]);
        }
        static const uint8_t WHITE[4] = { 255, 255, 255, 255 };
        TextureCreationOptions to;
        to.format = TextureFormat::RGBA8_UNORM;
        to.width = 1;
        to.height = 1;
        to.data = WHITE;
        const Texture w = ok ? Graphics::createTexture(to) : Texture();
        const Sampler ds = w ? Graphics::createSampler(SamplerCreationOptions()) : Sampler();
        if (!w || !ds) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("SpritePipeline::create: 셰이더·텍스처를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        spriteVertex = modules[0];
        spriteFragment = modules[1];
        glyphVertex = modules[2];
        glyphSnapVertex = modules[3];
        glyphBitmapFragment = modules[4];
        glyphSdfFragment = modules[5];
        sdfShapeVertex = modules[6];
        sdfShapeFragment = modules[7];
        polylineVertex = modules[8];
        polylineFragment = modules[9];
        polygonVertex = modules[10];
        polygonFragment = modules[11];
        nineSliceVertex = modules[12];
        tileVertex = modules[13];
        tileFragment = modules[14];
        sdfShapeGradientVertex = modules[15];
        sdfShapeGradientFragment = modules[16];
        polylineGradientVertex = modules[17];
        polylineGradientFragment = modules[18];
        polygonGradientVertex = modules[19];
        polygonGradientFragment = modules[20];
        sdfShapeMaskVertex = modules[21];
        sdfShapeMaskFragment = modules[22];
        sdfShapeGradientMaskVertex = modules[23];
        sdfShapeGradientMaskFragment = modules[24];
        polylineMaskVertex = modules[25];
        polylineMaskFragment = modules[26];
        polylineGradientMaskVertex = modules[27];
        polylineGradientMaskFragment = modules[28];
        polygonMaskVertex = modules[29];
        polygonMaskFragment = modules[30];
        polygonGradientMaskVertex = modules[31];
        polygonGradientMaskFragment = modules[32];
        spriteMaskVertex = modules[33];
        spriteMaskFragment = modules[34];
        nineSliceMaskVertex = modules[35];
        tileMaskVertex = modules[36];
        tileMaskFragment = modules[37];
        glyphMaskVertex = modules[38];
        glyphSnapMaskVertex = modules[39];
        glyphBitmapMaskFragment = modules[40];
        glyphSdfMaskFragment = modules[41];
        spriteLitVertex = modules[42];
        spriteLitFragment = modules[43];
        nineSliceLitVertex = modules[44];
        tileLitVertex = modules[45];
        tileLitFragment = modules[46];
        sdfShapeLitFragment = modules[47];
        polylineLitFragment = modules[48];
        polygonLitFragment = modules[49];
        white = w;
        defaultSampler = ds;
        return true;
    }

    bool SpriteMaterial::create(const SpritePipeline& pipeline, SpriteMode mode_) {
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("SpriteMaterial::create: 만들지 않은 SpritePipeline"); return false; }
        if (mode_ != SpriteMode::SOLID && mode_ != SpriteMode::BLENDED && mode_ != SpriteMode::LIT) {
            YR_DEBUG_ALERT("SpriteMaterial::create: 모르는 모드", static_cast<uint32_t>(mode_));
            return false;
        }
        if (mode_ == SpriteMode::LIT && maskOn) { YR_DEBUG_ALERT("SpriteMaterial::create: LIT 는 마스크와 함께 쓰지 않음(먼저 setMask(nullptr))"); return false; }
        UniformBuffer ub = colorBuffer;
        if (!ub) {
            UniformBufferCreationOptions uo;
            uo.size = sizeof(Block);   // 마스크 칸까지(보통 판은 앞 color 만 읽음)
            uo.initialData = &block;
            ub = Graphics::createUniformBuffer(uo);
            if (!ub) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("SpriteMaterial::create: 색 버퍼를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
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
        vertex = pipeline.spriteVertex;
        maskVertex = pipeline.spriteMaskVertex;
        fragment = pipeline.spriteFragment;
        maskFragment = pipeline.spriteMaskFragment;
        litVertex = pipeline.spriteLitVertex;
        litFragment = pipeline.spriteLitFragment;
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

    bool SpriteMaterial::makeSet(ShaderResourceSet* out) const {
        const UniformBuffer* ubs[1] = { &colorBuffer };
        const Texture* base = texture ? &texture : &white;
        const bool lit = mode == SpriteMode::LIT;
        const Texture* ts[4] = { base, &maskTexture, &white, &white };
        if (lit) {   // 색, 법선, 높이, 스페큘러(없는 칸은 흰 텍스처 — 블록의 있음 표시로 거름)
            for (uint32_t i = 0; i < 3; ++i) { ts[1 + i] = litTextures[i] ? &litTextures[i] : &white; }
        }
        // 마스크 판은 샘플러 하나를 색·마스크가 나눔(yr_mask2d.h "샘플러"): 색 쪽 샘플러, 없으면 기본 옵션 샘플러.
        const Sampler* ss[1] = { sampler ? &sampler : &defaultSampler };
        ShaderResourceSetCreationOptions o;
        o.shader = lit ? &litFragment : maskOn ? &maskFragment : &fragment;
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
                YR_DEBUG_ALERT("SpriteMaterial: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        return true;
    }

    bool SpriteMaterial::applyPass() {
        // 인스턴스 꼴(SpriteBatch::update 가 쓰는 것): 위치·크기·기준점·(cos, sin)·uv·색.
        const VertexAttribute attributes[6] = {
            { 0, 0, 2, VertexType::F32, false },
            { 1, 8, 2, VertexType::F32, false },
            { 2, 16, 2, VertexType::F32, false },
            { 3, 24, 2, VertexType::F32, false },
            { 4, 32, 4, VertexType::F32, false },
            { 5, 48, 4, VertexType::U8, true },
        };
        PipelineCreationOptions po;
        po.instanceAttributes = attributes;
        po.instanceAttributeCount = 6;
        po.instanceStride = SpriteBatch::INSTANCE_STRIDE;
        po.topology = Topology::TRIANGLE_STRIP;
        const bool lit = mode == SpriteMode::LIT;
        po.vertexShader = lit ? &litVertex : maskOn ? &maskVertex : &vertex;
        po.fragmentShader = lit ? &litFragment : maskOn ? &maskFragment : &fragment;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.alphaBlend[0] = mode == SpriteMode::BLENDED ? AlphaBlend::normal() : AlphaBlend::overwrite();
        po.alphaBlend[1] = AlphaBlend::overwrite();   // LIT 의 G 버퍼 칸 1·2
        po.alphaBlend[2] = AlphaBlend::overwrite();
        return setPass(kind, po);
    }

    bool SpriteMaterial::setColor(const vec4& c) {
        block.color = c;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool SpriteMaterial::setTexture(const Texture* texture_, const Sampler* sampler_) {
        texture = texture_ ? *texture_ : Texture();
        sampler = sampler_ ? *sampler_ : Sampler();
        if (!colorBuffer) { return true; }
        ShaderResourceSet s;
        if (!makeSet(&s)) { return false; }
        setSet(s);
        return true;
    }

    bool SpriteMaterial::setLightTextures(const Texture* normal, const Texture* height, const Texture* specular) {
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

    bool SpriteMaterial::setHeight(float base, float scale) {
        if (!std::isfinite(base) || !std::isfinite(scale)) { YR_DEBUG_ALERT("SpriteMaterial::setHeight: 유한하지 않음"); return false; }
        block.lit[0].x = base;
        block.lit[0].y = scale;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool SpriteMaterial::setSpecular(float roughness, float intensity) {
        if (!(roughness >= 0.0f && roughness <= 1.0f && intensity >= 0.0f && intensity <= 1.0f)) {
            YR_DEBUG_ALERT("SpriteMaterial::setSpecular: 0~1 밖");
            return false;
        }
        block.lit[1].x = roughness;
        block.lit[1].y = intensity;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool SpriteMaterial::setMask(const Mask2D* m) {
        if (m && !m->isValid()) { YR_DEBUG_ALERT("SpriteMaterial::setMask: 맞지 않는 마스크"); return false; }
        if (m && mode == SpriteMode::LIT) { YR_DEBUG_ALERT("SpriteMaterial::setMask: LIT 는 마스크와 함께 쓰지 않음"); return false; }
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

    bool SpriteBatch::reserve(uint32_t count) {
        if (count <= instanceCapacity) { return true; }
        MeshCreationOptions mo;
        mo.vertexCount = count;
        mo.vertexStride = INSTANCE_STRIDE;
        mo.fixed = false;
        const Mesh m = Graphics::createMesh(mo);
        if (!m) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("SpriteBatch::reserve: 메시를 만들지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = count;
        instanceCount = 0;
        localBounds = AABB2D();
        return true;
    }

    bool SpriteBatch::update(const Sprite* sprites, uint32_t count) {
        if (count && !sprites) { YR_DEBUG_ALERT("SpriteBatch::update: nullptr", count); return false; }
        if (count > UINT32_MAX / INSTANCE_STRIDE) { YR_DEBUG_ALERT("SpriteBatch::update: 너무 많음", count); return false; }

        // 1. 인스턴스 꼴로 옮기고 경계를 셉니다.
        staging.resize(size_t(count) * INSTANCE_STRIDE);   // 들고 다시 씀(갱신마다 할당하지 않게)
        AABB2D b;
        for (uint32_t i = 0; i < count; ++i) {
            const Sprite& s = sprites[i];
            const float values[12] = { s.position.x, s.position.y, s.size.x, s.size.y, s.pivot.x, s.pivot.y,
                                       std::cos(s.angle), std::sin(s.angle), s.uv.x, s.uv.y, s.uv.z, s.uv.w };
            for (float v : values) {
                if (!std::isfinite(v)) { YR_DEBUG_ALERT("SpriteBatch::update: 유한하지 않은 값", i); return false; }
            }
            uint8_t* p = staging.data() + size_t(i) * INSTANCE_STRIDE;
            std::memcpy(p, values, sizeof(values));
            const uint8_t rgba[4] = { uint8_t(s.color), uint8_t(s.color >> 8), uint8_t(s.color >> 16), uint8_t(s.color >> 24) };
            std::memcpy(p + 48, rgba, 4);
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
        if (count > cap || !m) {   // 빈 묶음도 메시는 있어야 함(인스턴스 메시 없이 인스턴스 0 이면 그리기가 알림)
            cap = yr::max(yr::max(count, 1u), cap > UINT32_MAX / 2 ? UINT32_MAX : cap * 2);
            if (uint64_t(cap) * INSTANCE_STRIDE > UINT32_MAX) { cap = count; }
            MeshCreationOptions mo;
            mo.vertexCount = cap;
            mo.vertexStride = INSTANCE_STRIDE;
            mo.fixed = false;
            m = Graphics::createMesh(mo);
            if (!m) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("SpriteBatch::update: 메시를 만들지 못함", cap, static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }
        static const uint8_t EMPTY[INSTANCE_STRIDE] = {};
        if (!m.update(count ? staging.data() : EMPTY, count)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("SpriteBatch::update: 메시를 갱신하지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = cap;
        instanceCount = count;
        localBounds = b;
        return true;
    }

    SceneGeometry SpriteBatch::geometry() const {
        SceneGeometry g;
        g.instances = instances;
        g.count = 4;
        g.instanceCount = instanceCount;
        return g;
    }

    void SpriteBatch::apply(RenderItem2DBase* item) const {
        if (!item) { YR_DEBUG_ALERT("SpriteBatch::apply: nullptr"); return; }
        item->setGeometry(geometry());
        if (instanceCount && !localBounds.isEmpty()) { item->setLocalAABB(localBounds); }
    }
}
