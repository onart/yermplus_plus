#include "yr_effect_draw2d.h"
#include "yr_effect.h"
#include "../core/yr_algorithm.h"
#include "../core/yr_gfx.h"
#include "../core/yr_update_priority.h"
#include "../scene/yr_sprite.h"
#include "../scene/yr_sprite_sheet.h"

#include "effect/effect2d_vert_yrsh.h"
#include "effect/effect2d_strip_vert_yrsh.h"
#include "effect/effect2d_frag_yrsh.h"
#include "effect/effect2d_dissolve_frag_yrsh.h"
#include "effect/effect2d_flipbook_frag_yrsh.h"
#include "effect/effect2d_flipbook_dissolve_frag_yrsh.h"
#include "effect/effect2d_flow_frag_yrsh.h"
#include "effect/effect2d_flow_dissolve_frag_yrsh.h"
#include "effect/effect2d_scroll_frag_yrsh.h"
#include "effect/effect2d_scroll_dissolve_frag_yrsh.h"

#include <cmath>
#include <cstddef>
#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t NOISE_SIZE = 64;

        /// 이음매 없는 잡음(RGBA8). 채널마다 격자 4·8·16 을 더한 뒤 크기 순위로 바꿔 0~255 가 고르게 나옵니다.
        void makeNoise(uint8_t* out) {
            struct Texel {
                float value;
                uint32_t index;
            };
            Array<Texel> texels;
            texels.resize(NOISE_SIZE * NOISE_SIZE);
            for (uint32_t channel = 0; channel < 4; ++channel) {
                for (uint32_t i = 0; i < NOISE_SIZE * NOISE_SIZE; ++i) {
                    float sum = 0.0f, weight = 1.0f;
                    for (uint32_t cells = 4; cells <= 16; cells *= 2, weight *= 0.5f) {
                        const uint32_t step = NOISE_SIZE / cells, x = i % NOISE_SIZE, y = i / NOISE_SIZE;
                        float corner[4];
                        for (uint32_t k = 0; k < 4; ++k) {
                            uint32_t h = ((x / step + (k & 1)) % cells) * 0x9E3779B1u ^ ((y / step + (k >> 1)) % cells) * 0x85EBCA77u ^ (cells * 4 + channel) * 0xC2B2AE3Du;
                            h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
                            h = (h ^ (h >> 12)) * 0x297A2D39u;
                            corner[k] = float((h ^ (h >> 15)) >> 8) / 16777216.0f;
                        }
                        float fx = float(x % step) / float(step), fy = float(y % step) / float(step);
                        fx = fx * fx * (3.0f - 2.0f * fx);
                        fy = fy * fy * (3.0f - 2.0f * fy);
                        const float top = corner[0] + (corner[1] - corner[0]) * fx, bottom = corner[2] + (corner[3] - corner[2]) * fx;
                        sum += weight * (top + (bottom - top) * fy);
                    }
                    texels[i] = Texel{ sum, i };
                }
                sort(texels.begin(), texels.end(), [](const Texel& a, const Texel& b) { return a.value != b.value ? a.value < b.value : a.index < b.index; });
                for (uint32_t i = 0; i < NOISE_SIZE * NOISE_SIZE; ++i) { out[texels[i].index * 4 + channel] = uint8_t(i * 256 / (NOISE_SIZE * NOISE_SIZE)); }
            }
        }
    }

    detail::EffectShaders2D::EffectShaders2D() : DeviceListener(PRIORITY_ASSET) {}

    bool detail::EffectShaders2D::fillNoise() {
        Array<uint8_t> texels;
        texels.resize(NOISE_SIZE * NOISE_SIZE * 4);
        makeNoise(texels.data());
        TextureCreationOptions to;
        to.format = TextureFormat::RGBA8_UNORM;
        to.width = NOISE_SIZE;
        to.height = NOISE_SIZE;
        to.data = texels.data();
        if (noise) { return noise.recreate(to); }
        noise = Graphics::createTexture(to);
        return bool(noise);
    }

    void detail::EffectShaders2D::onDeviceRestored() {
        if (!noise || !isLostObject(noise.get())) { return; }
        if (!fillNoise() && Graphics::lastResult() != GfxResult::DEVICE_LOST) {
            YR_DEBUG_ALERT("EffectMaterial2D: 되살린 뒤 잡음을 다시 채우지 못함", static_cast<uint32_t>(Graphics::lastResult()));
        }
    }

    bool EffectMaterial2D::create(const SpritePipeline& pipeline, const EffectSurface2D& surface) {
        if (isCreated()) { return true; }
        if (uint32_t(surface.flow) > uint32_t(EffectFlow::MAP) || !std::isfinite(surface.flowStrength + surface.flowScale + surface.dissolveScale) ||
            !(surface.dissolveSoftness >= 0.0f && surface.dissolveEdge >= 0.0f && std::isfinite(surface.dissolveSoftness + surface.dissolveEdge))) {
            YR_DEBUG_ALERT("EffectMaterial2D::create: 흐름·녹음의 칸이 맞지 않음");
            return false;
        }
        if (surface.strip && surface.flow != EffectFlow::NONE) { YR_DEBUG_ALERT("EffectMaterial2D::create: 띠에는 흐름을 쓰지 못함"); return false; }
        const EffectScroll2D& scroll = surface.scroll;
        bool scrollOk = scroll.patternCount <= EffectScroll2D::MAX_PATTERNS && scroll.colorCount <= EffectScroll2D::MAX_COLORS && scroll.colorCount != 1 &&
                        std::isfinite(scroll.distort) && !(scroll.patternCount && surface.flow != EffectFlow::NONE);
        for (uint32_t i = 0; scrollOk && i < scroll.patternCount; ++i) {
            const EffectScroll2D::Pattern& p = scroll.patterns[i];
            scrollOk = p.tile.x > 0.0f && p.tile.y > 0.0f && std::isfinite(p.tile.x + p.tile.y + p.speed.x + p.speed.y);
        }
        for (uint32_t i = 0; scrollOk && i < scroll.colorCount; ++i) {
            const vec4& c = scroll.colors[i];
            scrollOk = scroll.stops[i] >= 0.0f && scroll.stops[i] <= 1.0f && !(i && !(scroll.stops[i] > scroll.stops[i - 1])) && std::isfinite(c.x + c.y + c.z + c.w);
        }
        if (!scrollOk) { YR_DEBUG_ALERT("EffectMaterial2D::create: 무늬의 칸이 맞지 않거나 흐름과 함께 씀"); return false; }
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
            static const uint8_t WHITE[4] = { 255, 255, 255, 255 };
            TextureCreationOptions to;
            to.format = TextureFormat::RGBA8_UNORM;
            to.width = 1;
            to.height = 1;
            to.data = WHITE;
            s->white = Graphics::createTexture(to);
            if (!s->vertex || !s->white) {
                if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                    YR_DEBUG_ALERT("EffectMaterial2D::create: 셰이더·텍스처를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
                }
                return false;
            }
        }

        // 2. 이 판의 조각 셰이더와 잡음, 샘플러: 처음 쓰는 머티리얼이 만듭니다.
        static const struct { const void* data; size_t size; } FRAGMENTS[8] = {
            { effect2d_frag_yrsh, effect2d_frag_yrsh_size },
            { effect2d_dissolve_frag_yrsh, effect2d_dissolve_frag_yrsh_size },
            { effect2d_flipbook_frag_yrsh, effect2d_flipbook_frag_yrsh_size },
            { effect2d_flipbook_dissolve_frag_yrsh, effect2d_flipbook_dissolve_frag_yrsh_size },
            { effect2d_flow_frag_yrsh, effect2d_flow_frag_yrsh_size },
            { effect2d_flow_dissolve_frag_yrsh, effect2d_flow_dissolve_frag_yrsh_size },
            { effect2d_scroll_frag_yrsh, effect2d_scroll_frag_yrsh_size },
            { effect2d_scroll_dissolve_frag_yrsh, effect2d_scroll_dissolve_frag_yrsh_size },
        };
        const uint32_t variant = (scroll.patternCount ? 3u : uint32_t(surface.flow)) * 2 + (surface.dissolve ? 1 : 0);
        ShaderModule& fragment = s->fragments[variant];
        if (!fragment) {
            ShaderModuleCreationOptions so;
            so.data = FRAGMENTS[variant].data;
            so.size = FRAGMENTS[variant].size;
            fragment = Graphics::createShaderModule(so);
        }
        if (surface.strip && !s->stripVertex) {
            ShaderModuleCreationOptions so;
            so.data = effect2d_strip_vert_yrsh;
            so.size = effect2d_strip_vert_yrsh_size;
            s->stripVertex = Graphics::createShaderModule(so);
        }
        const ShaderModule& vertex = surface.strip ? s->stripVertex : s->vertex;
        if (variant && !s->noise) { s->fillNoise(); }
        Sampler clampSampler, repeatSampler;
        if (variant) {
            SamplerCreationOptions so;
            clampSampler = Graphics::createSampler(so);
            so.addressU = so.addressV = AddressMode::REPEAT;
            repeatSampler = Graphics::createSampler(so);
        }
        if (!fragment || !vertex || (variant && (!s->noise || !clampSampler || !repeatSampler))) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("EffectMaterial2D::create: 띠·흐름·무늬·녹음의 셰이더·잡음을 만들지 못함", variant, static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }

        // 3. 색 버퍼·세트·조리법. 하나라도 못 만들면 처음 상태로.
        // 방향이 없는 플립북은 세기 0 의 잡음을 읽습니다(섞기만 함).
        const bool still = surface.flow == EffectFlow::FLIPBOOK && !surface.flowTexture;
        silhouette = surface.silhouette;
        // 흐름이 없으면 둘째 칸은 "띠의 uv" 표시(effect2d_frag_main.glsl).
        const float second = surface.flow == EffectFlow::NONE ? (surface.strip ? 1.0f : 0.0f) : still ? 0.0f : surface.flowStrength;
        block.params = vec4(silhouette ? 2.0f : block.params.x, second, surface.flowScale, surface.flowTexture ? 0.0f : 1.0f);
        block.dissolve = vec4(surface.dissolveScale, yr::max(surface.dissolveSoftness, 1e-4f), surface.dissolveEdge, surface.dissolveTexture ? 0.0f : 1.0f);
        block.edgeColor = surface.dissolveEdgeColor;
        if (surface.dissolveEdge <= 0.0f) { block.edgeColor.w = 0.0f; }
        if (scroll.patternCount) {
            const EffectScroll2D::Pattern& a = scroll.patterns[0];
            const EffectScroll2D::Pattern& z = scroll.patterns[1];
            const bool two = scroll.patternCount > 1;
            block.scrollTile = vec4(1.0f / a.tile.x, 1.0f / a.tile.y, two ? 1.0f / z.tile.x : 0.0f, two ? 1.0f / z.tile.y : 0.0f);
            block.scrollMix = vec4(scroll.distort, scroll.colorCount ? 1.0f : 0.0f, a.texture ? 0.0f : 1.0f, two && !z.texture ? 1.0f : 0.0f);
            for (uint32_t i = 0; i < EffectScroll2D::MAX_COLORS && scroll.colorCount; ++i) {
                block.gradient[i] = scroll.colors[yr::min(i, scroll.colorCount - 1)];
                block.stops[i / 4][i % 4] = i < scroll.colorCount ? scroll.stops[i] : 2.0f + float(i);
            }
        }
        UniformBufferCreationOptions uo;
        static_assert(offsetof(Block, scrollTile) == PLAIN_BLOCK, "effect2d_frag_main.glsl 의 EffectMaterial");
        uo.size = scroll.patternCount ? sizeof(Block) : PLAIN_BLOCK;
        uo.initialData = &block;
        buffer = Graphics::createUniformBuffer(uo);
        if (!buffer) {
            if (Graphics::lastResult() != GfxResult::DEVICE_LOST) {
                YR_DEBUG_ALERT("EffectMaterial2D::create: 색 버퍼를 만들지 못함", static_cast<uint32_t>(Graphics::lastResult()));
            }
            return false;
        }
        shared = s;
        flow = surface.flow;
        dissolves = surface.dissolve;
        patterns = scroll.patternCount;
        for (uint32_t i = 0; i < patterns; ++i) { patternTextures[i] = scroll.patterns[i].texture ? *scroll.patterns[i].texture : Texture(); }
        linear = clampSampler;
        repeat = repeatSampler;
        flowTexture = surface.flowTexture ? *surface.flowTexture : Texture();
        dissolveTexture = surface.dissolveTexture ? *surface.dissolveTexture : Texture();
        // 인스턴스 꼴(EffectBatch2D::update 가 쓰는 것): 가운데·크기·(cos, sin)·uv·색·상태·다음 컷(또는 위상).
        const VertexAttribute attributes[7] = {
            { 0, 0, 2, VertexType::F32, false },
            { 1, 8, 2, VertexType::F32, false },
            { 2, 16, 2, VertexType::F32, false },
            { 3, 24, 4, VertexType::F32, false },
            { 4, 40, 4, VertexType::U8, true },
            { 5, 44, 4, VertexType::U8, true },
            { 6, 48, 4, VertexType::F32, false },
        };
        // 띠(EffectStripBatch2D::update 가 쓰는 것): 시작의 두 끝·끝의 두 끝·컷의 uv·(컷 안의 자리 둘, 폭 둘)·색 둘·상태 둘·간 거리 둘·무늬가 흐른 만큼.
        const VertexAttribute stripAttributes[10] = {
            { 0, 0, 4, VertexType::F32, false },
            { 1, 16, 4, VertexType::F32, false },
            { 2, 32, 4, VertexType::F32, false },
            { 3, 48, 4, VertexType::F32, false },
            { 4, 64, 4, VertexType::U8, true },
            { 5, 68, 4, VertexType::U8, true },
            { 6, 72, 4, VertexType::U8, true },
            { 7, 76, 4, VertexType::U8, true },
            { 8, 80, 2, VertexType::F32, false },
            { 9, 88, 4, VertexType::U16, true },
        };
        PipelineCreationOptions po;
        po.instanceAttributes = surface.strip ? stripAttributes : attributes;
        po.instanceAttributeCount = surface.strip ? 10 : 7;
        po.instanceStride = surface.strip ? EffectSurface2D::STRIP_STRIDE : EffectBatch2D::INSTANCE_STRIDE;
        po.topology = Topology::TRIANGLE_STRIP;
        po.vertexShader = &vertex;
        po.fragmentShader = &fragment;
        po.cullMode = Culling::NONE;
        po.depthStencil.depthTest = false;
        po.depthStencil.depthWrite = false;
        po.alphaBlend[0] = AlphaBlend::pma();
        ShaderResourceSet set;
        if (!makeSet(&set) || !setPass(pipeline.pass(), po)) {
            buffer = UniformBuffer();
            flowTexture = dissolveTexture = patternTextures[0] = patternTextures[1] = Texture();
            shared = SharedPtr<detail::EffectShaders2D, true>();
            return false;
        }
        setSet(set);
        live = s;
        return true;
    }

    bool EffectMaterial2D::makeSet(ShaderResourceSet* out) const {
        const UniformBuffer* ubs[1] = { &buffer };
        const Texture* ts[5] = { texture ? &texture : &shared->white };
        uint32_t textures = 1;
        if (flow != EffectFlow::NONE) { ts[textures++] = flowTexture ? &flowTexture : &shared->noise; }
        if (patterns) {
            ts[textures++] = patternTextures[0] ? &patternTextures[0] : &shared->noise;
            ts[textures++] = patterns < 2 ? &shared->white : patternTextures[1] ? &patternTextures[1] : &shared->noise;
            ts[textures++] = &shared->noise;
        }
        if (dissolves) { ts[textures++] = dissolveTexture ? &dissolveTexture : &shared->noise; }
        const bool plain = textures == 1;
        const Sampler* ss[2] = { sampler || plain ? &sampler : &linear, &repeat };
        ShaderResourceSetCreationOptions o;
        o.shader = &shared->fragments[(patterns ? 3u : uint32_t(flow)) * 2 + (dissolves ? 1 : 0)];
        o.set = 2;
        o.uniformBuffers = ubs;
        o.uniformBufferCount = 1;
        o.textures = ts;
        o.textureCount = textures;
        o.samplers = ss;
        o.samplerCount = plain ? (sampler ? 1 : 0) : 2;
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
        block.params.x = silhouette ? 2.0f : premultiplied ? 1.0f : 0.0f;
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
        if (!std::isfinite(draw.scrollRate.x + draw.scrollRate.y + draw.scrollRate.z + draw.scrollRate.w) || !std::isfinite(draw.stretch) || draw.stretch < 0.0f || !std::isfinite(draw.pivot.x) || !std::isfinite(draw.pivot.y)) {
            YR_DEBUG_ALERT("EffectBatch2D::update: 늘이기·기준점·무늬 속도가 맞지 않음");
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
            const uint32_t age = clock - p.birth()[i];
            const vec4 next = draw.scroll ? EffectScroll2D::offset(draw.scrollRate, uint64_t(age) * 1000) : draw.flowPeriodNs ? vec4(flowPhase(age, draw.flowPeriodNs), 0, 0, 0) : cuts && cut < draw.spriteCount - 1 ? cuts[cut + 1].uv : uv;
            const float values[10] = { cx, cy, w, h, c, s, uv.x, uv.y, uv.z, uv.w };
            uint8_t* out = staging.data() + size_t(n) * INSTANCE_STRIDE;
            std::memcpy(out, values, sizeof(values));
            const float bytes[8] = { color[0][i], color[1][i], color[2][i], color[3][i], additive[i], dissolve[i], f - float(cut),
                                     float((p.ordinal()[i] * 0x9E3779B1u) >> 24) / 255.0f };
            for (uint32_t k = 0; k < 8; ++k) { out[40 + k] = uint8_t(clamp(bytes[k], 0.0f, 1.0f) * 255.0f + 0.5f); }
            const float after[4] = { next.x, next.y, next.z, next.w };
            std::memcpy(out + 48, after, sizeof(after));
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
        if (!instanceCount) { g.kind = SceneGeometryKind::NONE; }   // 그리기의 instanceCount 0 은 "메시 전체"라, 비었으면 그리지 않게
        g.instanceCount = instanceCount;
        item->setGeometry(g);
        if (!localBounds.isEmpty()) { item->setLocalAABB(localBounds); }
    }
}
