#include "yr_effect_draw2d.h"
#include "yr_effect.h"
#include "../core/yr_algorithm.h"
#include "../core/yr_gfx.h"
#include "../scene/yr_sprite.h"
#include "../scene/yr_sprite_sheet.h"

#include "effect/effect2d_vert_yrsh.h"
#include "effect/effect2d_frag_yrsh.h"

#include <cmath>
#include <cstring>

namespace yr {
    bool EffectMaterial2D::create(const SpritePipeline& pipeline) {
        if (isCreated()) { return true; }
        if (!pipeline.isCreated()) { YR_DEBUG_ALERT("EffectMaterial2D::create: 만들지 않은 SpritePipeline"); return false; }

        // 1. 셰이더 모듈·흰 텍스처: 살아 있는 다른 이펙트 머티리얼의 것을 같이 씀. 약한 참조라 마지막 머티리얼과 함께 사라짐.
        static WeakPtr<detail::EffectShaders2D> live;
        SharedPtr<detail::EffectShaders2D, true> s = live.lock();
        if (!s) {
            s = makeShared<detail::EffectShaders2D, true>();
            ShaderModuleCreationOptions so;
            so.data = effect2d_vert_yrsh;
            so.size = effect2d_vert_yrsh_size;
            s->vertex = Graphics::createShaderModule(so);
            so.data = effect2d_frag_yrsh;
            so.size = effect2d_frag_yrsh_size;
            s->fragment = Graphics::createShaderModule(so);
            static const uint8_t WHITE[4] = { 255, 255, 255, 255 };
            TextureCreationOptions to;
            to.format = TextureFormat::RGBA8_UNORM;
            to.width = 1;
            to.height = 1;
            to.data = WHITE;
            s->white = Graphics::createTexture(to);
            if (!s->vertex || !s->fragment || !s->white) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("EffectMaterial2D::create: 셰이더·텍스처를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }

        // 2. 색 버퍼·세트·조리법. 하나라도 못 만들면 처음 상태로.
        UniformBufferCreationOptions uo;
        uo.size = sizeof(Block);
        uo.initialData = &block;
        buffer = Graphics::createUniformBuffer(uo);
        if (!buffer) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("EffectMaterial2D::create: 색 버퍼를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        shared = s;
        // 인스턴스 꼴(EffectBatch2D::update 가 쓰는 것): 가운데·크기·(cos, sin)·uv·색·상태.
        const VertexAttribute attributes[6] = {
            { 0, 0, 2, VertexType::F32, false },
            { 1, 8, 2, VertexType::F32, false },
            { 2, 16, 2, VertexType::F32, false },
            { 3, 24, 4, VertexType::F32, false },
            { 4, 40, 4, VertexType::U8, true },
            { 5, 44, 4, VertexType::U8, true },
        };
        PipelineCreationOptions po;
        po.instanceAttributes = attributes;
        po.instanceAttributeCount = 6;
        po.instanceStride = EffectBatch2D::INSTANCE_STRIDE;
        po.topology = Topology::TRIANGLE_STRIP;
        po.vertexShader = &s->vertex;
        po.fragmentShader = &s->fragment;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.alphaBlend[0] = AlphaBlend::pma();
        ShaderResourceSet set;
        if (!makeSet(&set) || !setPass(pipeline.pass(), po)) {
            buffer = UniformBuffer();
            shared = SharedPtr<detail::EffectShaders2D, true>();
            return false;
        }
        setSet(set);
        live = s;
        return true;
    }

    bool EffectMaterial2D::makeSet(ShaderResourceSet* out) const {
        const UniformBuffer* ubs[1] = { &buffer };
        const Texture* ts[1] = { texture ? &texture : &shared->white };
        const Sampler* ss[1] = { &sampler };
        ShaderResourceSetCreationOptions o;
        o.shader = &shared->fragment;
        o.set = 2;
        o.uniformBuffers = ubs;
        o.uniformBufferCount = 1;
        o.textures = ts;
        o.textureCount = 1;
        o.samplers = ss;
        o.samplerCount = sampler ? 1 : 0;
        *out = Graphics::createShaderResourceSet(o);
        if (!*out) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("EffectMaterial2D: 세트를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        return true;
    }

    bool EffectMaterial2D::setColor(const vec4& c) {
        block.color = c;
        return !buffer || buffer.update(&block);
    }

    bool EffectMaterial2D::setTexture(const Texture* texture_, const Sampler* sampler_, bool premultiplied) {
        texture = texture_ ? *texture_ : Texture();
        sampler = sampler_ ? *sampler_ : Sampler();
        block.params.x = premultiplied ? 1.0f : 0.0f;
        if (!buffer) { return true; }
        ShaderResourceSet s;
        if (!makeSet(&s) || !buffer.update(&block)) { return false; }
        setSet(s);
        return true;
    }

    bool EffectBatch2D::update(const EffectPlayer& player, uint32_t emitter, const EffectDraw2D& draw) {
        // 1. 인자.
        if (emitter >= player.emitterCount()) { YR_DEBUG_ALERT("EffectBatch2D::update: 없는 이미터", emitter); return false; }
        const SpriteSheet::Entry* cuts = nullptr;
        if (draw.sheet) {
            const Array<SpriteSheet::Entry>& all = draw.sheet->sprites();
            if (!draw.sheet->texture()) { YR_DEBUG_ALERT("EffectBatch2D::update: 텍스처를 묶지 않은 시트"); return false; }
            if (!draw.spriteCount || draw.firstSprite >= all.size() || draw.spriteCount > all.size() - draw.firstSprite) {
                YR_DEBUG_ALERT("EffectBatch2D::update: 시트 밖의 컷", draw.firstSprite, draw.spriteCount);
                return false;
            }
            cuts = all.data() + draw.firstSprite;
        }
        if (!std::isfinite(draw.stretch) || draw.stretch < 0.0f || !std::isfinite(draw.pivot.x) || !std::isfinite(draw.pivot.y)) {
            YR_DEBUG_ALERT("EffectBatch2D::update: 늘이기·기준점이 맞지 않음");
            return false;
        }

        const EffectParticles& p = player.particles(emitter);
        const uint32_t count = p.count();
        const bool local = player.effect()->emitters()[emitter].space == EffectSpace::LOCAL;
        const vec3 origin = local ? player.position() : vec3(0, 0, 0);
        const vec3 ax = local ? player.axisX() : vec3(1, 0, 0), ay = local ? player.axisY() : vec3(0, 1, 0), az = local ? player.axisZ() : vec3(0, 0, 1);
        const float poseAngle = std::atan2(ax.y, ax.x);
        const float* px = p.column(EffectColumn::POSITION_X);
        const float* py = p.column(EffectColumn::POSITION_Y);
        const float* pz = p.column(EffectColumn::POSITION_Z);
        const float* vx = p.column(EffectColumn::VELOCITY_X);
        const float* vy = p.column(EffectColumn::VELOCITY_Y);
        const float* vz = p.column(EffectColumn::VELOCITY_Z);
        const float* sx = p.column(EffectColumn::SIZE_X);
        const float* sy = p.column(EffectColumn::SIZE_Y);
        const float* angle = p.column(EffectColumn::ROTATION);
        const float* frame = p.column(EffectColumn::FRAME);
        const float* color[4] = { p.column(EffectColumn::COLOR_R), p.column(EffectColumn::COLOR_G), p.column(EffectColumn::COLOR_B), p.column(EffectColumn::COLOR_A) };
        const float* additive = p.column(EffectColumn::ADDITIVE);
        const float* dissolve = p.column(EffectColumn::DISSOLVE);

        // 2. 순서. 파티클은 태어난 순서로 놓여 있으므로 NONE·BIRTH 는 그대로입니다.
        bool sorted = false;
        switch (draw.sort) {
        case EffectSort::NONE:
        case EffectSort::BIRTH:
            break;
        case EffectSort::BACK_TO_FRONT:
            order.resize(count);
            for (uint32_t i = 0; i < count; ++i) { order[i] = Key{ origin.z + ax.z * px[i] + ay.z * py[i] + az.z * pz[i], i }; }
            sort(order.begin(), order.end(), [](const Key& a, const Key& b) { return a.z != b.z ? a.z < b.z : a.index < b.index; });
            sorted = true;
            break;
        default:
            YR_DEBUG_ALERT("EffectBatch2D::update: 모르는 정렬", static_cast<uint32_t>(draw.sort));
            return false;
        }

        // 3. 인스턴스 꼴로 옮기고 경계를 셉니다.
        staging.resize(size_t(count) * INSTANCE_STRIDE);   // 들고 다시 씀(갱신마다 할당하지 않게)
        const uint32_t clock = player.clock(emitter);
        AABB2D b;
        for (uint32_t n = 0; n < count; ++n) {
            const uint32_t i = sorted ? order[n].index : n;
            float w = sx[i], a = angle[i] + poseAngle;
            const float h = sy[i];
            if (draw.stretch > 0.0f) {
                const float dx = ax.x * vx[i] + ay.x * vy[i] + az.x * vz[i], dy = ax.y * vx[i] + ay.y * vy[i] + az.y * vz[i];
                const float speed = std::sqrt(dx * dx + dy * dy);
                if (speed > 0.0f) {
                    a = std::atan2(dy, dx);
                    w += speed * draw.stretch;
                }
            }
            const float c = std::cos(a), s = std::sin(a);
            const float ox = (0.5f - draw.pivot.x) * w, oy = (0.5f - draw.pivot.y) * h;
            const float cx = origin.x + ax.x * px[i] + ay.x * py[i] + az.x * pz[i] + c * ox - s * oy;
            const float cy = origin.y + ax.y * px[i] + ay.y * py[i] + az.y * pz[i] + s * ox + c * oy;
            const float ex = 0.5f * (std::fabs(c * w) + std::fabs(s * h)), ey = 0.5f * (std::fabs(s * w) + std::fabs(c * h));
            if (!std::isfinite(cx + cy + ex + ey)) { YR_DEBUG_ALERT("EffectBatch2D::update: 유한하지 않은 값", i); return false; }
            b.min.x = yr::min(b.min.x, cx - ex); b.min.y = yr::min(b.min.y, cy - ey);
            b.max.x = yr::max(b.max.x, cx + ex); b.max.y = yr::max(b.max.y, cy + ey);

            // 컷: 끝 컷에서는 다음이 없으므로 비율 0.
            const float last = float(cuts ? draw.spriteCount - 1 : 0);
            const float f = clamp(frame[i], 0.0f, last);
            const uint32_t cut = uint32_t(f);
            const vec4 uv = cuts ? cuts[cut].uv : vec4(0, 0, 1, 1);
            const float values[10] = { cx, cy, w, h, c, s, uv.x, uv.y, uv.z, uv.w };
            uint8_t* out = staging.data() + size_t(n) * INSTANCE_STRIDE;
            std::memcpy(out, values, sizeof(values));
            const uint32_t life = p.life()[i];
            const float bytes[8] = { color[0][i], color[1][i], color[2][i], color[3][i], additive[i], dissolve[i], f - float(cut),
                                     life ? float(clock - p.birth()[i]) / float(life) : 0.0f };
            for (uint32_t k = 0; k < 8; ++k) { out[40 + k] = uint8_t(clamp(bytes[k], 0.0f, 1.0f) * 255.0f + 0.5f); }
        }

        // 4. 메시: 이미터의 최대 개수만큼 한 번 만들고 그 안에서 갱신.
        Mesh m = instances;
        uint32_t cap = instanceCapacity;
        if (!m || count > cap) {
            cap = yr::max(p.capacity(), 1u);
            MeshCreationOptions mo;
            mo.vertexCount = cap;
            mo.vertexStride = INSTANCE_STRIDE;
            mo.fixed = false;
            m = Graphics::createMesh(mo);
            if (!m) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("EffectBatch2D::update: 메시를 만들지 못함", cap, static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }
        if (count && !m.update(staging.data(), count)) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("EffectBatch2D::update: 메시를 갱신하지 못함", count, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        instances = m;
        instanceCapacity = cap;
        instanceCount = count;
        // 비었으면 재생기 자리의 점(빈 경계는 씬에 넣을 수 없음).
        localBounds = count ? b : AABB2D(vec2(player.position().x, player.position().y), vec2(player.position().x, player.position().y));
        return true;
    }

    void EffectBatch2D::apply(RenderItem2DBase* item) const {
        if (!item) { YR_DEBUG_ALERT("EffectBatch2D::apply: nullptr"); return; }
        SceneGeometry g;
        g.instances = instances;
        g.count = 4;
        g.instanceCount = instanceCount;
        item->setGeometry(g);
        if (!localBounds.isEmpty()) { item->setLocalAABB(localBounds); }
    }
}
