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
        uo.size = sizeof(vec4);
        uo.initialData = &color;
        const UniformBuffer ub = Graphics::createUniformBuffer(uo);
        ShaderResourceSet s;
        if (ub) {
            const UniformBuffer* ubs[1] = { &ub };
            ShaderResourceSetCreationOptions o;
            o.shader = &pipeline.sdfShapeFragment;
            o.set = 2;
            o.uniformBuffers = ubs;
            o.uniformBufferCount = 1;
            s = Graphics::createShaderResourceSet(o);
        }
        if (!s) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("ShapeMaterial::create: 색 버퍼·세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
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
        po.vertexShader = &pipeline.sdfShapeVertex;
        po.fragmentShader = &pipeline.sdfShapeFragment;
        po.topology = Topology::TRIANGLE_STRIP;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.alphaBlend[0] = AlphaBlend::pma();
        if (!setPass(pipeline.pass(), po)) { return false; }
        colorBuffer = ub;
        setSet(s);
        return true;
    }

    bool ShapeMaterial::setColor(const vec4& c) {
        color = c;
        if (!colorBuffer) { return true; }
        return colorBuffer.update(&color);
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
}
