#include "yr_shape2d.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"

#include "../core/yr_algorithm.h"
#include <cmath>
#include <cstring>

namespace yr {
    SdfShape SdfShape::rect(const vec2& center, const vec2& halfSize, uint32_t fill) {
        SdfShape s;
        s.center = center;
        s.halfSize = halfSize;
        s.fillColor = fill;
        return s;
    }

    SdfShape SdfShape::roundRect(const vec2& center, const vec2& halfSize, float cornerRadius, uint32_t fill) {
        SdfShape s;
        s.center = center;
        s.halfSize = halfSize;
        s.cornerRadius = cornerRadius;
        s.fillColor = fill;
        return s;
    }

    SdfShape SdfShape::circle(const vec2& center, float radius, uint32_t fill) {
        SdfShape s;
        s.center = center;
        s.halfSize = vec2(radius, radius);
        s.cornerRadius = radius;
        s.fillColor = fill;
        return s;
    }

    SdfShape SdfShape::ellipse(const vec2& center, const vec2& radii, uint32_t fill) {
        SdfShape s;
        s.center = center;
        s.halfSize = radii;
        s.fillColor = fill;
        s.kind = SdfShapeKind::ELLIPSE;
        return s;
    }

    SdfShape SdfShape::capsule(const vec2& a, const vec2& b, float radius, uint32_t fill) {
        SdfShape s;
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        s.center = vec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        s.halfSize = vec2(len * 0.5f + radius, radius);
        s.angle = len > 0.0f ? std::atan2(dy, dx) : 0.0f;
        s.cornerRadius = radius;
        s.fillColor = fill;
        return s;
    }

    bool ShapeMaterial::create(const SpritePipeline& pipeline) {
        if (isCreated()) { return true; }
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("ShapeMaterial::create: 만들지 않은 SpritePipeline"); return false; }
        UniformBufferCreationOptions uo;
        uo.size = sizeof(Block);   // 그라디언트 칸까지(보통 변형은 앞 color 만 읽음)
        uo.initialData = &block;
        const UniformBuffer ub = Graphics::createUniformBuffer(uo);
        if (!ub) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ShapeMaterial::create: 색 버퍼를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        colorBuffer = ub;
        kind = pipeline.pass();
        litKind = pipeline.gbuffer();
        shaders = pipeline.shaders;
        if (!usePipeline()) { colorBuffer = UniformBuffer(); return false; }
        return true;
    }

    bool ShapeMaterial::usePipeline() {
        // 변형 번호 = 그라디언트 1 | 마스크 2(보통, 그라디언트, 마스크, 둘 다)
        static constexpr detail::SpriteShader VERTICES[4] = { detail::SpriteShader::SDF_SHAPE_VERT, detail::SpriteShader::SDF_SHAPE_GRADIENT_VERT, detail::SpriteShader::SDF_SHAPE_MASK_VERT, detail::SpriteShader::SDF_SHAPE_GRADIENT_MASK_VERT };
        static constexpr detail::SpriteShader FRAGMENTS[4] = { detail::SpriteShader::SDF_SHAPE_FRAG, detail::SpriteShader::SDF_SHAPE_GRADIENT_FRAG, detail::SpriteShader::SDF_SHAPE_MASK_FRAG, detail::SpriteShader::SDF_SHAPE_GRADIENT_MASK_FRAG };
        const uint32_t variant = (gradientOn ? 1u : 0u) | (maskOn ? 2u : 0u);
        const ShaderModule& frag = shaders->get(litOn ? detail::SpriteShader::SDF_SHAPE_LIT_FRAG : FRAGMENTS[variant]);
        const UniformBuffer* ubs[1] = { &colorBuffer };
        const Texture* ts[1] = { &maskTexture };
        const Sampler* ss[1] = { &maskSampler };
        ShaderResourceSetCreationOptions o;
        o.shader = &frag;
        o.set = 2;
        o.uniformBuffers = ubs;
        o.uniformBufferCount = 1;
        if (maskOn) {
            o.textures = ts;
            o.textureCount = 1;
            o.samplers = ss;
            o.samplerCount = maskSampler ? 1 : 0;   // 없으면 마스크 텍스처의 기본 샘플러
        }
        const ShaderResourceSet s = Graphics::createShaderResourceSet(o);
        if (!s) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ShapeMaterial: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        // 인스턴스 꼴(ShapeBatch::update 가 쓰는 것): 가운데·반 크기·(cos, sin)·(모서리, 테두리, 종류)·채움 색·테두리 색.
        const VertexAttribute attributes[6] = {
            { 0, 0, 2, VertexType::F32, false },
            { 1, 8, 2, VertexType::F32, false },
            { 2, 16, 2, VertexType::F32, false },
            { 3, 24, 3, VertexType::F32, false },
            { 4, 36, 4, VertexType::U8, true },
            { 5, 40, 4, VertexType::U8, true },
        };
        PipelineCreationOptions po;
        po.instanceAttributes = attributes;
        po.instanceAttributeCount = 6;
        po.instanceStride = ShapeBatch::INSTANCE_STRIDE;
        po.topology = Topology::TRIANGLE_STRIP;
        po.vertexShader = &shaders->get(VERTICES[variant]);
        po.fragmentShader = &frag;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.alphaBlend[0] = litOn ? AlphaBlend::overwrite() : AlphaBlend::pma();
        po.alphaBlend[1] = AlphaBlend::overwrite();   // LIT 의 G 버퍼 칸 1·2
        po.alphaBlend[2] = AlphaBlend::overwrite();
        if (!setPass(litOn ? litKind : kind, po)) { return false; }
        clearPass(litOn ? kind : litKind);   // 다른 종류의 조리법은 뺌(LIT ↔ 보통)
        setSet(s);
        return true;
    }

    bool ShapeMaterial::setColor(const vec4& c) {
        block.color = c;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool ShapeMaterial::setGradient(const Gradient2D* g) {
        vec4 packed[detail::GRADIENT_VECTORS];
        if (g && !detail::packGradient(*g, packed)) { YR_DEBUG_ALERT("ShapeMaterial::setGradient: 맞지 않는 그라디언트"); return false; }
        if (g && litOn) { YR_DEBUG_ALERT("ShapeMaterial::setGradient: LIT 와 함께 쓰지 않음"); return false; }
        const bool was = gradientOn;
        if (g) {
            gradient = *g;
            for (uint32_t i = 0; i < detail::GRADIENT_VECTORS; ++i) { block.grad[i] = packed[i]; }
        }
        gradientOn = g != nullptr;
        if (!colorBuffer) { return true; }
        if (g && !colorBuffer.update(&block)) { return false; }
        return was == gradientOn ? true : usePipeline();
    }

    bool ShapeMaterial::setLit(bool on) {
#if !defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        if (on) { LOGWARN("[shape2d] ShapeMaterial: LIT is not built (YERM_LIGHT2D is OFF)"); return false; }
#endif
        if (on && (gradientOn || maskOn)) { YR_DEBUG_ALERT("ShapeMaterial::setLit: 그라디언트·마스크와 함께 쓰지 않음"); return false; }
        if (on == litOn) { return true; }
        litOn = on;
        if (!colorBuffer) { return true; }
        return usePipeline();
    }

    bool ShapeMaterial::setHeight(float base) {
        if (!std::isfinite(base)) { YR_DEBUG_ALERT("ShapeMaterial::setHeight: 유한하지 않음"); return false; }
        block.lit[0].x = base;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool ShapeMaterial::setSpecular(float roughness, float intensity) {
        if (!(roughness >= 0.0f && roughness <= 1.0f && intensity >= 0.0f && intensity <= 1.0f)) {
            YR_DEBUG_ALERT("ShapeMaterial::setSpecular: 0~1 밖");
            return false;
        }
        block.lit[1].x = roughness;
        block.lit[1].y = intensity;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool ShapeMaterial::setMask(const Mask2D* m) {
        if (m && !m->isValid()) { YR_DEBUG_ALERT("ShapeMaterial::setMask: 맞지 않는 마스크"); return false; }
        if (m && litOn) { YR_DEBUG_ALERT("ShapeMaterial::setMask: LIT 와 함께 쓰지 않음"); return false; }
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
        return usePipeline();   // 세트(마스크 텍스처)는 늘 다시
    }

    bool ShapeBatch::reserve(uint32_t count) {
        if (count <= instanceCapacity) { return true; }
        MeshCreationOptions mo;
        mo.vertexCount = count;
        mo.vertexStride = INSTANCE_STRIDE;
        mo.fixed = false;
        const Mesh m = Graphics::createMesh(mo);
        if (!m) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ShapeBatch::reserve: 메시를 만들지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = count;
        instanceCount = 0;
        localBounds = AABB2D();
        return true;
    }

    bool ShapeBatch::update(const SdfShape* shapes, uint32_t count) {
        if (count && !shapes) { YR_DEBUG_ALERT("ShapeBatch::update: nullptr", count); return false; }
        if (count > UINT32_MAX / INSTANCE_STRIDE) { YR_DEBUG_ALERT("ShapeBatch::update: 너무 많음", count); return false; }

        // 1. 인스턴스 꼴로 옮기고 경계를 셉니다.
        staging.resize(size_t(count) * INSTANCE_STRIDE);   // 들고 다시 씀(갱신마다 할당하지 않게)
        AABB2D b;
        for (uint32_t i = 0; i < count; ++i) {
            const SdfShape& s = shapes[i];
            if (s.kind != SdfShapeKind::ROUND_RECT && s.kind != SdfShapeKind::ELLIPSE) {
                YR_DEBUG_ALERT("ShapeBatch::update: 모르는 종류", i, static_cast<uint32_t>(s.kind));
                return false;
            }
            const float corner = yr::max(0.0f, yr::min(s.cornerRadius, yr::min(s.halfSize.x, s.halfSize.y)));
            const float values[9] = { s.center.x, s.center.y, s.halfSize.x, s.halfSize.y, std::cos(s.angle), std::sin(s.angle),
                                      corner, s.strokeWidth, float(static_cast<uint32_t>(s.kind)) };
            for (float v : values) {
                if (!std::isfinite(v)) { YR_DEBUG_ALERT("ShapeBatch::update: 유한하지 않은 값", i); return false; }
            }
            if (s.halfSize.x < 0.0f || s.halfSize.y < 0.0f || s.strokeWidth < 0.0f) {
                YR_DEBUG_ALERT("ShapeBatch::update: 음수 반 크기·테두리", i);
                return false;
            }
            uint8_t* p = staging.data() + size_t(i) * INSTANCE_STRIDE;
            std::memcpy(p, values, sizeof(values));
            const uint8_t rgba[8] = { uint8_t(s.fillColor), uint8_t(s.fillColor >> 8), uint8_t(s.fillColor >> 16), uint8_t(s.fillColor >> 24),
                                      uint8_t(s.strokeColor), uint8_t(s.strokeColor >> 8), uint8_t(s.strokeColor >> 16), uint8_t(s.strokeColor >> 24) };
            std::memcpy(p + 36, rgba, 8);
            // 돌린 틀의 반 크기 사각형을 감싼 AABB: 반 폭 = |cos|·hx + |sin|·hy, 반 높이 = |sin|·hx + |cos|·hy.
            const float ca = std::abs(values[4]), sa = std::abs(values[5]);
            const float ex = ca * s.halfSize.x + sa * s.halfSize.y, ey = sa * s.halfSize.x + ca * s.halfSize.y;
            b.min.x = yr::min(b.min.x, s.center.x - ex); b.min.y = yr::min(b.min.y, s.center.y - ey);
            b.max.x = yr::max(b.max.x, s.center.x + ex); b.max.y = yr::max(b.max.y, s.center.y + ey);
        }

        // 2. 메시: 용량 안이면 갱신, 넘치면 두 배로 새로(SpriteBatch::update 와 같음).
        Mesh m = instances;
        uint32_t cap = instanceCapacity;
        if (count > cap || !m) {
            cap = yr::max(yr::max(count, 1u), cap > UINT32_MAX / 2 ? UINT32_MAX : cap * 2);
            if (uint64_t(cap) * INSTANCE_STRIDE > UINT32_MAX) { cap = count; }
            MeshCreationOptions mo;
            mo.vertexCount = cap;
            mo.vertexStride = INSTANCE_STRIDE;
            mo.fixed = false;
            m = Graphics::createMesh(mo);
            if (!m) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("ShapeBatch::update: 메시를 만들지 못함", cap, static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }
        static const uint8_t EMPTY[INSTANCE_STRIDE] = {};
        if (!m.update(count ? staging.data() : EMPTY, count)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ShapeBatch::update: 메시를 갱신하지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = cap;
        instanceCount = count;
        localBounds = b;
        return true;
    }

    SceneGeometry ShapeBatch::geometry() const {
        SceneGeometry g;
        g.instances = instances;
        g.count = 4;
        g.instanceCount = instanceCount;
        return g;
    }

    void ShapeBatch::apply(RenderItem2DBase* item) const {
        if (!item) { YR_DEBUG_ALERT("ShapeBatch::apply: nullptr"); return; }
        item->setGeometry(geometry());
        if (instanceCount && !localBounds.isEmpty()) { item->setLocalAABB(localBounds); }
    }

    bool ShapeRenderer::setShapes(const SdfShape* s, uint32_t count) {
        if (!shapes.update(s, count)) { return false; }
        shapes.apply(&item);
        return true;
    }

    bool PolylineMaterial::create(const SpritePipeline& pipeline) {
        if (isCreated()) { return true; }
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("PolylineMaterial::create: 만들지 않은 SpritePipeline"); return false; }
        UniformBufferCreationOptions uo;
        uo.size = sizeof(Block);   // 그라디언트 칸까지(보통 변형은 앞 color 만 읽음)
        uo.initialData = &block;
        const UniformBuffer ub = Graphics::createUniformBuffer(uo);
        if (!ub) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("PolylineMaterial::create: 색 버퍼를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        colorBuffer = ub;
        kind = pipeline.pass();
        litKind = pipeline.gbuffer();
        shaders = pipeline.shaders;
        if (!usePipeline()) { colorBuffer = UniformBuffer(); return false; }
        return true;
    }

    bool PolylineMaterial::usePipeline() {
        // 변형 번호 = 그라디언트 1 | 마스크 2(보통, 그라디언트, 마스크, 둘 다)
        static constexpr detail::SpriteShader VERTICES[4] = { detail::SpriteShader::POLYLINE_VERT, detail::SpriteShader::POLYLINE_GRADIENT_VERT, detail::SpriteShader::POLYLINE_MASK_VERT, detail::SpriteShader::POLYLINE_GRADIENT_MASK_VERT };
        static constexpr detail::SpriteShader FRAGMENTS[4] = { detail::SpriteShader::POLYLINE_FRAG, detail::SpriteShader::POLYLINE_GRADIENT_FRAG, detail::SpriteShader::POLYLINE_MASK_FRAG, detail::SpriteShader::POLYLINE_GRADIENT_MASK_FRAG };
        const uint32_t variant = (gradientOn ? 1u : 0u) | (maskOn ? 2u : 0u);
        const ShaderModule& frag = shaders->get(litOn ? detail::SpriteShader::POLYLINE_LIT_FRAG : FRAGMENTS[variant]);
        const UniformBuffer* ubs[1] = { &colorBuffer };
        const Texture* ts[1] = { &maskTexture };
        const Sampler* ss[1] = { &maskSampler };
        ShaderResourceSetCreationOptions o;
        o.shader = &frag;
        o.set = 2;
        o.uniformBuffers = ubs;
        o.uniformBufferCount = 1;
        if (maskOn) {
            o.textures = ts;
            o.textureCount = 1;
            o.samplers = ss;
            o.samplerCount = maskSampler ? 1 : 0;   // 없으면 마스크 텍스처의 기본 샘플러
        }
        const ShaderResourceSet s = Graphics::createShaderResourceSet(o);
        if (!s) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("PolylineMaterial: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        // 구간 인스턴스 꼴(PolylineBatch::update 가 쓰는 것): (p0, p1)·(p2, p3)·(반 폭, miterLimit, 표시)·색.
        const VertexAttribute attributes[4] = {
            { 0, 0, 4, VertexType::F32, false },
            { 1, 16, 4, VertexType::F32, false },
            { 2, 32, 3, VertexType::F32, false },
            { 3, 44, 4, VertexType::U8, true },
        };
        PipelineCreationOptions po;
        po.instanceAttributes = attributes;
        po.instanceAttributeCount = 4;
        po.instanceStride = PolylineBatch::INSTANCE_STRIDE;
        po.topology = Topology::TRIANGLE_STRIP;
        po.vertexShader = &shaders->get(VERTICES[variant]);
        po.fragmentShader = &frag;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.alphaBlend[0] = litOn ? AlphaBlend::overwrite() : AlphaBlend::pma();
        po.alphaBlend[1] = AlphaBlend::overwrite();   // LIT 의 G 버퍼 칸 1·2
        po.alphaBlend[2] = AlphaBlend::overwrite();
        if (!setPass(litOn ? litKind : kind, po)) { return false; }
        clearPass(litOn ? kind : litKind);   // 다른 종류의 조리법은 뺌(LIT ↔ 보통)
        setSet(s);
        return true;
    }

    bool PolylineMaterial::setColor(const vec4& c) {
        block.color = c;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool PolylineMaterial::setGradient(const Gradient2D* g) {
        vec4 packed[detail::GRADIENT_VECTORS];
        if (g && !detail::packGradient(*g, packed)) { YR_DEBUG_ALERT("PolylineMaterial::setGradient: 맞지 않는 그라디언트"); return false; }
        if (g && litOn) { YR_DEBUG_ALERT("PolylineMaterial::setGradient: LIT 와 함께 쓰지 않음"); return false; }
        const bool was = gradientOn;
        if (g) {
            gradient = *g;
            for (uint32_t i = 0; i < detail::GRADIENT_VECTORS; ++i) { block.grad[i] = packed[i]; }
        }
        gradientOn = g != nullptr;
        if (!colorBuffer) { return true; }
        if (g && !colorBuffer.update(&block)) { return false; }
        return was == gradientOn ? true : usePipeline();
    }

    bool PolylineMaterial::setLit(bool on) {
#if !defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        if (on) { LOGWARN("[shape2d] PolylineMaterial: LIT is not built (YERM_LIGHT2D is OFF)"); return false; }
#endif
        if (on && (gradientOn || maskOn)) { YR_DEBUG_ALERT("PolylineMaterial::setLit: 그라디언트·마스크와 함께 쓰지 않음"); return false; }
        if (on == litOn) { return true; }
        litOn = on;
        if (!colorBuffer) { return true; }
        return usePipeline();
    }

    bool PolylineMaterial::setHeight(float base) {
        if (!std::isfinite(base)) { YR_DEBUG_ALERT("PolylineMaterial::setHeight: 유한하지 않음"); return false; }
        block.lit[0].x = base;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool PolylineMaterial::setSpecular(float roughness, float intensity) {
        if (!(roughness >= 0.0f && roughness <= 1.0f && intensity >= 0.0f && intensity <= 1.0f)) {
            YR_DEBUG_ALERT("PolylineMaterial::setSpecular: 0~1 밖");
            return false;
        }
        block.lit[1].x = roughness;
        block.lit[1].y = intensity;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool PolylineMaterial::setMask(const Mask2D* m) {
        if (m && !m->isValid()) { YR_DEBUG_ALERT("PolylineMaterial::setMask: 맞지 않는 마스크"); return false; }
        if (m && litOn) { YR_DEBUG_ALERT("PolylineMaterial::setMask: LIT 와 함께 쓰지 않음"); return false; }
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
        return usePipeline();   // 세트(마스크 텍스처)는 늘 다시
    }

    bool PolylineBatch::reserve(uint32_t segments) {
        if (segments <= instanceCapacity) { return true; }
        MeshCreationOptions mo;
        mo.vertexCount = segments;
        mo.vertexStride = INSTANCE_STRIDE;
        mo.fixed = false;
        const Mesh m = Graphics::createMesh(mo);
        if (!m) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("PolylineBatch::reserve: 메시를 만들지 못함", segments, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = segments;
        instanceCount = 0;
        localBounds = AABB2D();
        return true;
    }

    bool PolylineBatch::update(const Polyline* lines, uint32_t count) {
        if (count && !lines) { YR_DEBUG_ALERT("PolylineBatch::update: nullptr", count); return false; }

        // 1. 검사하고 폴리라인마다 같은 점을 하나로 쳐 구간 인스턴스로 옮깁니다. 끝(이음 없음) 쪽의 바깥 점은 구간을 되비춘 점입니다
        //    (셰이더가 정규화할 수 있게, Catmull-Rom 의 가상 제어점과 같은 꼴).
        staging.clear();
        AABB2D b;
        uint32_t segments = 0;
        for (uint32_t li = 0; li < count; ++li) {
            const Polyline& L = lines[li];
            if (L.count && !L.points) { YR_DEBUG_ALERT("PolylineBatch::update: 점 nullptr", li); return false; }
            if (!(L.width > 0.0f) || !std::isfinite(L.width) || !(L.miterLimit >= 1.0f) || !std::isfinite(L.miterLimit)) {
                YR_DEBUG_ALERT("PolylineBatch::update: 폭·miterLimit", li);
                return false;
            }
            if (uint32_t(L.join) > uint32_t(LineJoin::BEVEL) || uint32_t(L.cap) > uint32_t(LineCap::SQUARE)) {
                YR_DEBUG_ALERT("PolylineBatch::update: 모르는 이음·끝", li);
                return false;
            }
            points.clear();
            for (uint32_t i = 0; i < L.count; ++i) {
                const vec2& p = L.points[i];
                if (!std::isfinite(p.x) || !std::isfinite(p.y)) { YR_DEBUG_ALERT("PolylineBatch::update: 유한하지 않은 점", li, i); return false; }
                if (points.size() && points[points.size() - 1].x == p.x && points[points.size() - 1].y == p.y) { continue; }
                points.pushBack(p);
            }
            if (L.closed && points.size() > 2 && points[0].x == points[points.size() - 1].x && points[0].y == points[points.size() - 1].y) {
                points.popBack();
            }
            const uint32_t n = uint32_t(points.size());
            if (n < 2) { continue; }
            const bool closed = L.closed && n > 2;
            const uint32_t segs = closed ? n : n - 1;
            if (segs > (UINT32_MAX / INSTANCE_STRIDE) - segments) { YR_DEBUG_ALERT("PolylineBatch::update: 너무 많음", li); return false; }
            const float half = L.width * 0.5f;
            const float flagsBase = float(uint32_t(L.join) | (uint32_t(L.cap) << 2) | (L.pixelWidth ? 64u : 0u));
            staging.resize(size_t(segments + segs) * INSTANCE_STRIDE);
            for (uint32_t i = 0; i < segs; ++i) {
                const uint32_t i1 = i, i2 = (i + 1) % n;
                const bool hasPrev = closed || i > 0, hasNext = closed || i + 2 < n;
                const vec2 p1 = points[i1], p2 = points[i2];
                const vec2 p0 = hasPrev ? points[(i1 + n - 1) % n] : vec2(p1.x * 2.0f - p2.x, p1.y * 2.0f - p2.y);
                const vec2 p3 = hasNext ? points[(i2 + 1) % n] : vec2(p2.x * 2.0f - p1.x, p2.y * 2.0f - p1.y);
                const float values[11] = { p0.x, p0.y, p1.x, p1.y, p2.x, p2.y, p3.x, p3.y, half, L.miterLimit,
                                           flagsBase + (hasPrev ? 16.0f : 0.0f) + (hasNext ? 32.0f : 0.0f) };
                uint8_t* q = staging.data() + size_t(segments + i) * INSTANCE_STRIDE;
                std::memcpy(q, values, sizeof(values));
                const uint8_t rgba[4] = { uint8_t(L.color), uint8_t(L.color >> 8), uint8_t(L.color >> 16), uint8_t(L.color >> 24) };
                std::memcpy(q + 44, rgba, 4);
            }
            segments += segs;
            // 경계: 점의 AABB 를 반 폭 × max(miterLimit, √2) 만큼(픽셀 폭은 지역 크기를 모름 — 넓히지 않음).
            const float grow = L.pixelWidth ? 0.0f : half * yr::max(L.miterLimit, 1.4142136f);
            for (uint32_t i = 0; i < n; ++i) {
                b.min.x = yr::min(b.min.x, points[i].x - grow); b.min.y = yr::min(b.min.y, points[i].y - grow);
                b.max.x = yr::max(b.max.x, points[i].x + grow); b.max.y = yr::max(b.max.y, points[i].y + grow);
            }
        }

        // 2. 메시: 용량 안이면 갱신, 넘치면 두 배로 새로(SpriteBatch::update 와 같음).
        Mesh m = instances;
        uint32_t cap = instanceCapacity;
        if (segments > cap || !m) {
            cap = yr::max(yr::max(segments, 1u), cap > UINT32_MAX / 2 ? UINT32_MAX : cap * 2);
            if (uint64_t(cap) * INSTANCE_STRIDE > UINT32_MAX) { cap = segments; }
            MeshCreationOptions mo;
            mo.vertexCount = cap;
            mo.vertexStride = INSTANCE_STRIDE;
            mo.fixed = false;
            m = Graphics::createMesh(mo);
            if (!m) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("PolylineBatch::update: 메시를 만들지 못함", cap, static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }
        static const uint8_t EMPTY[INSTANCE_STRIDE] = {};
        if (!m.update(segments ? staging.data() : EMPTY, segments)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("PolylineBatch::update: 메시를 갱신하지 못함", segments, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = cap;
        instanceCount = segments;
        localBounds = b;
        return true;
    }

    SceneGeometry PolylineBatch::geometry() const {
        SceneGeometry g;
        g.instances = instances;
        g.count = 4;
        g.instanceCount = instanceCount;
        return g;
    }

    void PolylineBatch::apply(RenderItem2DBase* item) const {
        if (!item) { YR_DEBUG_ALERT("PolylineBatch::apply: nullptr"); return; }
        item->setGeometry(geometry());
        if (instanceCount && !localBounds.isEmpty()) { item->setLocalAABB(localBounds); }
    }

    bool PolylineRenderer::setLines(const Polyline* l, uint32_t count) {
        if (!lines.update(l, count)) { return false; }
        lines.apply(&item);
        return true;
    }

    bool PolygonMaterial::create(const SpritePipeline& pipeline) {
        if (isCreated()) { return true; }
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("PolygonMaterial::create: 만들지 않은 SpritePipeline"); return false; }
        UniformBufferCreationOptions uo;
        uo.size = sizeof(Block);   // 그라디언트 칸까지(보통 변형은 앞 color 만 읽음)
        uo.initialData = &block;
        const UniformBuffer ub = Graphics::createUniformBuffer(uo);
        if (!ub) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("PolygonMaterial::create: 색 버퍼를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        colorBuffer = ub;
        kind = pipeline.pass();
        litKind = pipeline.gbuffer();
        shaders = pipeline.shaders;
        if (!usePipeline()) { colorBuffer = UniformBuffer(); return false; }
        return true;
    }

    bool PolygonMaterial::usePipeline() {
        // 변형 번호 = 그라디언트 1 | 마스크 2(보통, 그라디언트, 마스크, 둘 다)
        static constexpr detail::SpriteShader VERTICES[4] = { detail::SpriteShader::POLYGON_VERT, detail::SpriteShader::POLYGON_GRADIENT_VERT, detail::SpriteShader::POLYGON_MASK_VERT, detail::SpriteShader::POLYGON_GRADIENT_MASK_VERT };
        static constexpr detail::SpriteShader FRAGMENTS[4] = { detail::SpriteShader::POLYGON_FRAG, detail::SpriteShader::POLYGON_GRADIENT_FRAG, detail::SpriteShader::POLYGON_MASK_FRAG, detail::SpriteShader::POLYGON_GRADIENT_MASK_FRAG };
        const uint32_t variant = (gradientOn ? 1u : 0u) | (maskOn ? 2u : 0u);
        const ShaderModule& frag = shaders->get(litOn ? detail::SpriteShader::POLYGON_LIT_FRAG : FRAGMENTS[variant]);
        const UniformBuffer* ubs[1] = { &colorBuffer };
        const Texture* ts[1] = { &maskTexture };
        const Sampler* ss[1] = { &maskSampler };
        ShaderResourceSetCreationOptions o;
        o.shader = &frag;
        o.set = 2;
        o.uniformBuffers = ubs;
        o.uniformBufferCount = 1;
        if (maskOn) {
            o.textures = ts;
            o.textureCount = 1;
            o.samplers = ss;
            o.samplerCount = maskSampler ? 1 : 0;   // 없으면 마스크 텍스처의 기본 샘플러
        }
        const ShaderResourceSet s = Graphics::createShaderResourceSet(o);
        if (!s) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("PolygonMaterial: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        // 정점 꼴(PolygonBatch::update 가 쓰는 것): 위치·이음 벡터·밀 거리·색.
        const VertexAttribute attributes[4] = {
            { 0, 0, 2, VertexType::F32, false },
            { 1, 8, 2, VertexType::F32, false },
            { 2, 16, 1, VertexType::F32, false },
            { 3, 20, 4, VertexType::U8, true },
        };
        PipelineCreationOptions po;
        po.vertexAttributes = attributes;
        po.vertexAttributeCount = 4;
        po.vertexStride = PolygonBatch::VERTEX_STRIDE;
        po.topology = Topology::TRIANGLE_LIST;
        po.vertexShader = &shaders->get(VERTICES[variant]);
        po.fragmentShader = &frag;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.alphaBlend[0] = litOn ? AlphaBlend::overwrite() : AlphaBlend::pma();
        po.alphaBlend[1] = AlphaBlend::overwrite();   // LIT 의 G 버퍼 칸 1·2
        po.alphaBlend[2] = AlphaBlend::overwrite();
        if (!setPass(litOn ? litKind : kind, po)) { return false; }
        clearPass(litOn ? kind : litKind);   // 다른 종류의 조리법은 뺌(LIT ↔ 보통)
        setSet(s);
        return true;
    }

    bool PolygonMaterial::setColor(const vec4& c) {
        block.color = c;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool PolygonMaterial::setGradient(const Gradient2D* g) {
        vec4 packed[detail::GRADIENT_VECTORS];
        if (g && !detail::packGradient(*g, packed)) { YR_DEBUG_ALERT("PolygonMaterial::setGradient: 맞지 않는 그라디언트"); return false; }
        if (g && litOn) { YR_DEBUG_ALERT("PolygonMaterial::setGradient: LIT 와 함께 쓰지 않음"); return false; }
        const bool was = gradientOn;
        if (g) {
            gradient = *g;
            for (uint32_t i = 0; i < detail::GRADIENT_VECTORS; ++i) { block.grad[i] = packed[i]; }
        }
        gradientOn = g != nullptr;
        if (!colorBuffer) { return true; }
        if (g && !colorBuffer.update(&block)) { return false; }
        return was == gradientOn ? true : usePipeline();
    }

    bool PolygonMaterial::setLit(bool on) {
#if !defined(YR_LIGHT2D)   // 빌드 옵션 YERM_LIGHT2D
        if (on) { LOGWARN("[shape2d] PolygonMaterial: LIT is not built (YERM_LIGHT2D is OFF)"); return false; }
#endif
        if (on && (gradientOn || maskOn)) { YR_DEBUG_ALERT("PolygonMaterial::setLit: 그라디언트·마스크와 함께 쓰지 않음"); return false; }
        if (on == litOn) { return true; }
        litOn = on;
        if (!colorBuffer) { return true; }
        return usePipeline();
    }

    bool PolygonMaterial::setHeight(float base) {
        if (!std::isfinite(base)) { YR_DEBUG_ALERT("PolygonMaterial::setHeight: 유한하지 않음"); return false; }
        block.lit[0].x = base;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool PolygonMaterial::setSpecular(float roughness, float intensity) {
        if (!(roughness >= 0.0f && roughness <= 1.0f && intensity >= 0.0f && intensity <= 1.0f)) {
            YR_DEBUG_ALERT("PolygonMaterial::setSpecular: 0~1 밖");
            return false;
        }
        block.lit[1].x = roughness;
        block.lit[1].y = intensity;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&block);
    }

    bool PolygonMaterial::setMask(const Mask2D* m) {
        if (m && !m->isValid()) { YR_DEBUG_ALERT("PolygonMaterial::setMask: 맞지 않는 마스크"); return false; }
        if (m && litOn) { YR_DEBUG_ALERT("PolygonMaterial::setMask: LIT 와 함께 쓰지 않음"); return false; }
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
        return usePipeline();   // 세트(마스크 텍스처)는 늘 다시
    }

    bool PolygonBatch::update(const Polygon* polygons, uint32_t count) {
        if (count && !polygons) { YR_DEBUG_ALERT("PolygonBatch::update: nullptr", count); return false; }

        // 1. 다각형마다 같은 점을 하나로 치고 삼각화합니다(이미 나눈 삼각형을 받았으면 둘 다 건너뛰고 그 삼각형을 검사만). 점 i 는 정점 둘: 안쪽(base + 2i, 밀 거리 −0.5)·프린지 바깥(base + 2i + 1, +0.5).
        //    삼각형은 안쪽 정점끼리, 프린지는 가장자리마다 사각형 하나(삼각형 둘).
        vertexStaging.clear();
        indexStaging.clear();
        AABB2D b;
        uint32_t vertices = 0;
        for (uint32_t pi = 0; pi < count; ++pi) {
            const Polygon& P = polygons[pi];
            if (P.count && !P.points) { YR_DEBUG_ALERT("PolygonBatch::update: 점 nullptr", pi); return false; }
            if (P.triangleCount && !P.triangles) { YR_DEBUG_ALERT("PolygonBatch::update: 삼각형 nullptr", pi); return false; }
            const bool given = P.triangles != nullptr;
            points.clear();
            for (uint32_t i = 0; i < P.count; ++i) {
                const vec2& p = P.points[i];
                if (!std::isfinite(p.x) || !std::isfinite(p.y)) { YR_DEBUG_ALERT("PolygonBatch::update: 유한하지 않은 점", pi, i); return false; }
                if (points.size() && points[points.size() - 1].x == p.x && points[points.size() - 1].y == p.y) {
                    if (given) { YR_DEBUG_ALERT("PolygonBatch::update: 삼각형을 준 다각형에 이웃한 같은 점", pi, i); return false; }
                    continue;
                }
                points.pushBack(p);
            }
            if (points.size() > 2 && points[0].x == points[points.size() - 1].x && points[0].y == points[points.size() - 1].y) {
                if (given) { YR_DEBUG_ALERT("PolygonBatch::update: 삼각형을 준 다각형의 끝 점이 처음과 같음", pi); return false; }
                points.popBack();
            }
            const uint32_t n = uint32_t(points.size());
            if (n < 3) { continue; }
            float area2 = 0.0f;
            for (uint32_t i = 0; i < n; ++i) {
                const vec2& a = points[i];
                const vec2& c = points[(i + 1) % n];
                area2 += a.x * c.y - c.x * a.y;
            }
            if (area2 == 0.0f) { continue; }
            if (uint64_t(vertices) + 2ull * n > UINT32_MAX / VERTEX_STRIDE) { YR_DEBUG_ALERT("PolygonBatch::update: 너무 많음", pi); return false; }
            const size_t firstIndex = indexStaging.size();
            if (given) {
                for (size_t k = 0; k < size_t(P.triangleCount) * 3u; ++k) {
                    if (P.triangles[k] >= n) { YR_DEBUG_ALERT("PolygonBatch::update: 삼각형 점 번호가 범위 밖", pi, uint64_t(k), P.triangles[k]); return false; }
                    indexStaging.pushBack(P.triangles[k]);
                }
            }
            else if (!detail::triangulatePolygon(points.data(), n, 0, indexStaging, work)) {
                YR_DEBUG_ALERT("PolygonBatch::update: 삼각화 실패(자기 교차?)", pi, n);
                return false;
            }
            for (size_t k = firstIndex; k < indexStaging.size(); ++k) { indexStaging[k] = vertices + 2 * indexStaging[k]; }
            for (uint32_t i = 0; i < n; ++i) {
                const uint32_t j = (i + 1) % n;
                const uint32_t ii = vertices + 2 * i, jj = vertices + 2 * j;
                const uint32_t quad[6] = { ii, jj, ii + 1, ii + 1, jj, jj + 1 };
                for (uint32_t q : quad) { indexStaging.pushBack(q); }
            }
            // 정점: 이음 벡터 = (앞 가장자리 바깥 법선 + 뒤 가장자리 바깥 법선) / (1 + 두 법선 내적), 길이 4 이하로.
            const float orient = area2 > 0.0f ? 1.0f : -1.0f;
            const uint8_t rgba[4] = { uint8_t(P.color), uint8_t(P.color >> 8), uint8_t(P.color >> 16), uint8_t(P.color >> 24) };
            vertexStaging.resize(size_t(vertices + 2 * n) * VERTEX_STRIDE);
            for (uint32_t i = 0; i < n; ++i) {
                const vec2& pv = points[(i + n - 1) % n];
                const vec2& p = points[i];
                const vec2& pn = points[(i + 1) % n];
                float ax = p.x - pv.x, ay = p.y - pv.y, bx = pn.x - p.x, by = pn.y - p.y;
                const float la = std::sqrt(ax * ax + ay * ay), lb = std::sqrt(bx * bx + by * by);
                ax /= la; ay /= la; bx /= lb; by /= lb;
                const float n0x = ay * orient, n0y = -ax * orient, n1x = by * orient, n1y = -bx * orient;
                const float den = yr::max(1.0f + n0x * n1x + n0y * n1y, 1e-4f);
                float dx = (n0x + n1x) / den, dy = (n0y + n1y) / den;
                const float dl = std::sqrt(dx * dx + dy * dy);
                if (dl > 4.0f) { dx *= 4.0f / dl; dy *= 4.0f / dl; }
                for (uint32_t side = 0; side < 2; ++side) {
                    const float v[5] = { p.x, p.y, dx, dy, side ? 0.5f : -0.5f };
                    uint8_t* q = vertexStaging.data() + size_t(vertices + 2 * i + side) * VERTEX_STRIDE;
                    std::memcpy(q, v, sizeof(v));
                    std::memcpy(q + 20, rgba, 4);
                }
                b.min.x = yr::min(b.min.x, p.x); b.min.y = yr::min(b.min.y, p.y);
                b.max.x = yr::max(b.max.x, p.x); b.max.y = yr::max(b.max.y, p.y);
            }
            vertices += 2 * n;
        }
        const uint32_t indices = uint32_t(indexStaging.size());

        // 2. 메시: 정점·인덱스 중 하나라도 넘치면 둘 다 두 배로 새로.
        Mesh m = mesh;
        uint32_t vcap = vertexCapacity, icap = indexCapacity;
        if (vertices > vcap || indices > icap || !m) {
            vcap = yr::max(yr::max(vertices, 3u), vcap > UINT32_MAX / 2 ? UINT32_MAX : vcap * 2);
            icap = yr::max(yr::max(indices, 3u), icap > UINT32_MAX / 2 ? UINT32_MAX : icap * 2);
            if (uint64_t(vcap) * VERTEX_STRIDE > UINT32_MAX) { vcap = vertices; }
            if (uint64_t(icap) * 4 > UINT32_MAX) { icap = indices; }
            MeshCreationOptions mo;
            mo.vertexCount = vcap;
            mo.vertexStride = VERTEX_STRIDE;
            mo.indexCount = icap;
            mo.indexSize = 4;
            mo.fixed = false;
            m = Graphics::createMesh(mo);
            if (!m) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("PolygonBatch::update: 메시를 만들지 못함", vcap, icap, static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }
        static const uint8_t EMPTY_V[VERTEX_STRIDE] = {};
        static const uint32_t EMPTY_I[1] = {};
        if (!m.update(vertices ? vertexStaging.data() : EMPTY_V, vertices, indices ? indexStaging.data() : EMPTY_I, indices)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("PolygonBatch::update: 메시를 갱신하지 못함", vertices, indices, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        mesh = m;
        vertexCapacity = vcap;
        indexCapacity = icap;
        verticesUsed = vertices;
        indicesUsed = indices;
        localBounds = b;
        return true;
    }

    SceneGeometry PolygonBatch::geometry() const {
        SceneGeometry g;
        g.mesh = mesh;
        g.count = indicesUsed;
        return g;
    }

    void PolygonBatch::apply(RenderItem2DBase* item) const {
        if (!item) { YR_DEBUG_ALERT("PolygonBatch::apply: nullptr"); return; }
        item->setGeometry(geometry());
        if (indicesUsed && !localBounds.isEmpty()) { item->setLocalAABB(localBounds); }
    }

    bool PolygonRenderer::setPolygons(const Polygon* p, uint32_t count) {
        if (!polygons.update(p, count)) { return false; }
        polygons.apply(&item);
        return true;
    }
}
