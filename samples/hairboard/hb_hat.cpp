// 헤어 보드의 2D 모자(hb_hat.h).
#include "hb_hat.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/physvis/yr_hair_batch.h"
#include "hb_hat_vert_yrsh.h"
#include "hb_hat_frag_yrsh.h"

#include <cmath>
#include <utility>

namespace yr::hb {
    namespace {
        constexpr uint32_t WIDTH = 380, HEIGHT = 260, FINE = 4;
        /// 그림의 반 크기와 한가운데 높이(머리 좌표), 앞모습이 보는 쪽(보드의 처음 보기와 같은 각 — 정측면).
        constexpr float HALF_X = 1.9f, HALF_Y = 1.3f, CENTER_Y = 1.0f, FACING = 0.5f;
        /// 챙과 몸통의 가운데 높이.
        constexpr float BRIM_Y = 0.50f;

        vec3 rightOf(uint32_t side) {
            const float yaw = FACING + (side == 0 ? 0.0f : 3.14159265f);
            return vec3(-std::cos(yaw), 0.0f, std::sin(yaw));
        }
        float ellipse(float x, float y, float cx, float cy, float rx, float ry) {
            const float dx = (x - cx) / rx, dy = (y - cy) / ry;
            return dx * dx + dy * dy;
        }
    }

    bool PictureHat::create() {
        vertex = Graphics::createShaderModule({ hb_hat_vert_yrsh, hb_hat_vert_yrsh_size });
        fragment = Graphics::createShaderModule({ hb_hat_frag_yrsh, hb_hat_frag_yrsh_size });
        if (!vertex || !fragment) { return false; }
        for (uint32_t n = 0; n < SIDES; ++n) {
            Side& s = sides[n];
            s.pixels.resize(size_t(WIDTH) * HEIGHT * 4);
            s.mask.resize(size_t(WIDTH) * HEIGHT);
            for (uint32_t i = 0; i < WIDTH * HEIGHT; ++i) {
                vec3 sum(0.0f, 0.0f, 0.0f);
                uint32_t shown = 0, hat = 0;
                for (uint32_t k = 0; k < FINE * FINE; ++k) {
                    const float x = ((float(i % WIDTH) + (float(k % FINE) + 0.5f) / float(FINE)) / float(WIDTH) * 2.0f - 1.0f) * HALF_X;
                    const float y = CENTER_Y - ((float(i / WIDTH) + (float(k / FINE) + 0.5f) / float(FINE)) / float(HEIGHT) * 2.0f - 1.0f) * HALF_Y;
                    const float brim = ellipse(x, y, 0.0f, BRIM_Y, 1.75f, 0.30f);
                    const float dome = y > BRIM_Y ? ellipse(x, y, 0.0f, BRIM_Y, 1.16f - 0.12f * (y - BRIM_Y), 1.12f) : 2.0f;
                    // 깃털은 앞모습에만, 몸통 옆에서 비스듬히 위로.
                    const float fx = (x - 1.05f) * 0.85f + (y - 1.35f) * 0.53f, fy = (y - 1.35f) * 0.85f - (x - 1.05f) * 0.53f;
                    const float feather = n == 0 ? ellipse(fx, fy, 0.0f, 0.0f, 0.62f, 0.13f) : 2.0f;
                    // 마스크는 깃털을 빼고 챙 둘레로 넉넉히 — 고개를 조금 들거나 숙여도 앞뒤가 갈린 자리가 챙 밖으로 안 드러남.
                    hat += ellipse(x, y, 0.0f, BRIM_Y - 0.05f, 1.85f, 0.45f) < 1.0f || dome < 1.0f ? 1 : 0;
                    vec3 c;
                    if (feather < 1.0f) { c = std::fabs(fy) < 0.018f ? vec3(0.55f, 0.16f, 0.12f) : vec3(0.88f, 0.34f, 0.24f); }
                    else if (dome < 1.0f && y > BRIM_Y + 0.02f + 0.10f * (x * x - 1.0f)) {
                        const float band = y - BRIM_Y - 0.10f * (x * x - 1.0f);
                        c = band < 0.24f ? vec3(0.75f, 0.22f, 0.20f) : vec3(0.25f, 0.33f, 0.52f) * (1.0f - 0.25f * std::fabs(x));
                    }
                    else if (brim < 1.0f) { c = vec3(0.22f, 0.29f, 0.47f); }
                    else { continue; }
                    // 테두리 선.
                    if ((feather >= 1.0f && dome >= 0.95f && brim > 0.94f) || (feather < 1.0f && feather > 0.86f)) { c = c * 0.45f; }
                    sum = sum + c;
                    ++shown;
                }
                const float share = shown ? 255.0f / float(shown) : 0.0f;
                s.pixels[i * 4] = uint8_t(sum.x * share + 0.5f);
                s.pixels[i * 4 + 1] = uint8_t(sum.y * share + 0.5f);
                s.pixels[i * 4 + 2] = uint8_t(sum.z * share + 0.5f);
                s.pixels[i * 4 + 3] = uint8_t(shown * 255 / (FINE * FINE));
                s.mask[i] = uint8_t(hat * 255 / (FINE * FINE));
            }
            TextureCreationOptions to;
            to.width = WIDTH;
            to.height = HEIGHT;
            to.data = s.pixels.data();
            s.picture = Graphics::createTexture(to);
            if (!s.picture) { return false; }
            const Texture* one[1] = { &s.picture };
            ShaderResourceSetCreationOptions so;
            so.shader = &fragment;
            so.textures = one;
            so.textureCount = 1;
            s.set = Graphics::createShaderResourceSet(so);
            if (!s.set) { return false; }
        }
        return true;
    }

    HairCover PictureHat::cover(uint32_t side, bool ownMask) const {
        HairCover c;
        c.mask = ownMask ? sides[side].mask.data() : sides[side].pixels.data() + 3;
        c.pixelBytes = ownMask ? 1 : 4;
        c.width = WIDTH;
        c.height = HEIGHT;
        c.center = vec3(0.0f, CENTER_Y, 0.0f);
        c.right = rightOf(side) * HALF_X;
        c.up = vec3(0.0f, HALF_Y, 0.0f);
        return c;
    }

    uint32_t PictureHat::sideOf(const HairView& v, const quat& rotation) const {
        return rotation.rotate(rightOf(0)).dot(v.right) >= 0.0f ? 0 : 1;
    }

    void PictureHat::draw(RenderPass& pass, const HairView& v, const vec3& position, const quat& rotation) {
        const TargetLayout layout = pass.targetLayout();
        size_t at = 0;
        while (at < pipelines.size() && !(pipelines[at].layout == layout)) { ++at; }
        if (at == pipelines.size()) {
            PipelineCreationOptions po;
            po.vertexShader = &vertex;
            po.fragmentShader = &fragment;
            po.cullMode = Culling::NONE;
            po.alphaBlend[0] = AlphaBlend::normal();
            po.targets = layout;   // 깊이는 보지도 쓰지도 않음(보통의 2D 그림)
            Made made;
            made.layout = layout;
            made.pipeline = Graphics::createPipeline(po);
            if (!made.pipeline) { LOGERROR("[hairboard] hat: pipeline", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); }
            pipelines.pushBack(std::move(made));   // 실패해도 넣어 매 프레임 다시 만들지 않음
        }
        if (!pipelines[at].pipeline) { return; }
        const ClipConvention clip = pass.clipConvention();
        const float flip = clip == ClipConvention::Y_FLIPPED || clip == ClipConvention::Z_MINUS1_Y_FLIPPED ? -1.0f : 1.0f;
        const bool srgb = layout.color[0] == TextureFormat::RGBA8_SRGB || layout.color[0] == TextureFormat::BGRA8_SRGB;
        const uint32_t side = sideOf(v, rotation);
        // hair_view.glsl 의 project 와 같은 식.
        const vec3 x = v.right * (1.0f / v.tanX) + v.forward * v.shiftX, y = (v.up * (1.0f / v.tanY) + v.forward * v.shiftY) * flip;
        const vec3 center = position + rotation.rotate(vec3(0.0f, CENTER_Y, 0.0f));
        const vec4 push[6] = {
            vec4(x, -x.dot(v.eye)), vec4(y, -y.dot(v.eye)), vec4(v.forward, -v.forward.dot(v.eye)),
            vec4(center, srgb ? 1.0f : 0.0f), vec4(rotation.rotate(rightOf(side) * HALF_X), 0.0f), vec4(rotation.rotate(vec3(0.0f, HALF_Y, 0.0f)), 0.0f),
        };
        DrawItem item;
        item.pipeline = &pipelines[at].pipeline;
        item.sets[0] = &sides[side].set;
        item.count = 6;
        item.push = push;
        item.pushSize = sizeof(push);
        pass.record(item);
    }
}
