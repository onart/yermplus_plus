// pma2d 블록(앱 요청 E43): SpriteMode::PMA(미리 곱한 알파 텍스처)를 스프라이트·9-slice·타일맵에서, 마스크 없이와 함께 그립니다.
// 텍스처 8×8 두 장은 같은 그림입니다: STRAIGHT 는 곱하지 않은 알파, PRE 는 미리 곱한 알파(알파 = k/5, 색은 5 의 배수라 곱한 값이 정확함).
//   세 번째 GLOW 는 색이 알파보다 큰 텍셀(알파 0 인 순수 더하기 포함)입니다.
// 장면(지움 (32, 64, 96, 255)/255, NEAREST, 텍셀 하나 = 8 픽셀이라 픽셀 중심이 텍셀 경계에 닿지 않음):
//   왼쪽 반 [0, 320) 은 STRAIGHT + BLENDED, 오른쪽 반은 같은 것을 320 옮겨 PRE + PMA. 위 줄 y 20 은 마스크 없음, 아래 줄 y 120 은 마스크(알파).
//   스프라이트(x 20)·9-slice(x 110, 가운데를 늘림)·타일맵(x 220, 2×2 칸). 머티리얼 색과 스프라이트 색 모두 반투명.
//   y 230: GLOW 스프라이트를 PMA 로(x 20 마스크 없음, x 110 마스크).
// 검사: 왼쪽·오른쪽 픽셀이 TOLERANCE 안에서 같음, GLOW 는 CPU 기준(텍스처 × 색 × 알파 + 바탕 × (1 − 알파))과 같음, 그린 자리가 모두 바탕과 다름.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_nine_slice.h"
#include "../../src/scene/yr_tile_map.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdlib>

namespace yr {
    namespace {
        constexpr uint32_t TEX = 8;
        const float CLEAR[3] = { 32.0f / 255.0f, 64.0f / 255.0f, 96.0f / 255.0f };
        const vec4 MATERIAL_COLOR(1.0f, 0.75f, 0.5f, 0.75f);
        constexpr uint32_t SPRITE_COLOR = 0xC0FF80E0u;   // 알파 192

        void straightTexel(uint32_t x, uint32_t y, uint8_t out[4]) {
            out[0] = uint8_t(((x * 7 + y * 3) % 18) * 15);
            out[1] = uint8_t(((x * 5 + y * 11) % 18) * 15);
            out[2] = uint8_t(((x * 13 + y * 2) % 18) * 15);
            out[3] = uint8_t(((x + y * 3) % 6) * 51);
        }
        void glowTexel(uint32_t x, uint32_t y, uint8_t out[4]) {
            out[0] = uint8_t(100 + x * 20);
            out[1] = uint8_t(60 + y * 20);
            out[2] = 80;
            out[3] = uint8_t((x % 3) * 30);   // 색보다 작음
        }

        class Pma2DBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 1;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = CLEAR[i]; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~Pma2DBlock() override {
                if (target) { view.removeTarget(target); }
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { YR_LOG("[pma2d] pipeline\n"); return false; }
                uint8_t pixels[4][TEX * TEX * 4];
                for (uint32_t y = 0; y < TEX; ++y) {
                    for (uint32_t x = 0; x < TEX; ++x) {
                        const uint32_t at = (y * TEX + x) * 4;
                        straightTexel(x, y, pixels[0] + at);
                        for (int c = 0; c < 3; ++c) { pixels[1][at + c] = uint8_t(uint32_t(pixels[0][at + c]) * pixels[0][at + 3] / 255); }
                        pixels[1][at + 3] = pixels[0][at + 3];
                        glowTexel(x, y, pixels[2] + at);
                        pixels[3][at] = pixels[3][at + 1] = pixels[3][at + 2] = 255;
                        pixels[3][at + 3] = maskAlpha(x);
                    }
                }
                for (int i = 0; i < 4; ++i) {
                    TextureCreationOptions to;
                    to.format = TextureFormat::RGBA8_UNORM;
                    to.width = TEX;
                    to.height = TEX;
                    to.data = pixels[i];
                    textures[i] = Graphics::createTexture(to);
                    if (!textures[i]) { YR_LOG("[pma2d] texture %d\n", i); return false; }
                }
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if (!nearest || !set.setGrid(TEX, TEX, 4, 4, 0, 0, 2)) { YR_LOG("[pma2d] sampler, tile set\n"); return false; }

                bool ok = true;
                for (uint32_t side = 0; side < 2 && ok; ++side) {
                    const float x0 = side ? 320.0f : 0.0f;
                    const SpriteMode mode = side ? SpriteMode::PMA : SpriteMode::BLENDED;
                    const Mask2D mask = Mask2D::fromRect(&textures[3], nullptr, AABB2D(vec2(x0, 100), vec2(x0 + 320, 200)));
                    for (uint32_t row = 0; row < 2 && ok; ++row) {
                        const uint32_t k = side * 2 + row;
                        const float y0 = row ? 120.0f : 20.0f;
                        const Mask2D* m = row ? &mask : nullptr;
                        Sprite s;
                        s.position = vec2(x0 + 20, y0);
                        s.size = vec2(64, 64);
                        s.color = SPRITE_COLOR;
                        ok = ok && addSprite(k, mode, textures[side], m, s);
                        NineSlice n;
                        n.position = vec2(x0 + 110, y0);
                        n.size = vec2(96, 64);
                        n.innerUv = vec4(0.25f, 0.25f, 0.75f, 0.75f);
                        n.border = vec4(16, 16, 16, 16);
                        n.color = SPRITE_COLOR;
                        ok = ok && nineMats[k].create(pipe, mode) && nineMats[k].setTexture(&textures[side], &nearest) && nineMats[k].setColor(MATERIAL_COLOR) &&
                             nineMats[k].setMask(m) && nines[k].setSlices(&n, 1);
                        nines[k].item.setMaterial(&nineMats[k]);
                        ok = ok && scene.add(&nines[k].item);
                        TileMap& map = maps[k].map;
                        ok = ok && map.setCellSize(vec2(32, 32)) && map.setOrigin(vec2(x0 + 220, y0)) && map.addLayer(2, 2, &set) == 0;
                        for (uint32_t t = 0; ok && t < 4; ++t) { ok = map.layer(0).setTile(t & 1, t >> 1, TileCell{ uint16_t(t + 1) }); }
                        ok = ok && maps[k].build(pipe, mode) && maps[k].material(0)->setTexture(&textures[side], &nearest) &&
                             maps[k].material(0)->setColor(MATERIAL_COLOR) && maps[k].material(0)->setMask(m);
                        for (uint32_t i = 0; ok && i < maps[k].itemCount(); ++i) { ok = scene.add(&maps[k].items()[i]); }
                    }
                }
                const Mask2D glowMask = Mask2D::fromRect(&textures[3], nullptr, AABB2D(vec2(110, 230), vec2(174, 294)));
                for (uint32_t i = 0; i < 2 && ok; ++i) {
                    Sprite s;
                    s.position = vec2(i ? 110.0f : 20.0f, 230);
                    s.size = vec2(64, 64);
                    s.color = SPRITE_COLOR;
                    ok = addSprite(4 + i, SpriteMode::PMA, textures[2], i ? &glowMask : nullptr, s);
                }
                if (!ok) { YR_LOG("[pma2d] objects\n"); return false; }
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { YR_LOG("[pma2d] view\n"); return false; }
                return true;
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.result != GfxResult::OK || img.width != 640 || img.height != 360 || img.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[pma2d] f%u readback %u (640x360 only)\n", frame, unsigned(img.result));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(img.data);
                uint32_t fails = 0, drawn[6] = {};
                int maxPair = 0, maxGlow = 0;
                for (int y = 0; y < 220; ++y) {
                    for (int x = 0; x < 320; ++x) {
                        const uint8_t* a = px + size_t(y) * img.rowBytes + size_t(x) * 4;
                        const uint8_t* b = a + 320 * 4;
                        int diff = 0, clear = 0;
                        for (int c = 0; c < 3; ++c) {
                            diff = yr::max(diff, std::abs(int(a[c]) - int(b[c])));
                            clear = yr::max(clear, std::abs(int(a[c]) - int(std::lround(CLEAR[c] * 255.0f))));
                        }
                        if (clear > 8) { ++drawn[(y >= 100 ? 3 : 0) + (x < 100 ? 0 : x < 214 ? 1 : 2)]; }
                        maxPair = yr::max(maxPair, diff);
                        if (diff > TOLERANCE && ++fails <= 8) {
                            YR_LOG("[pma2d] f%u pair (%d,%d) straight %u %u %u pma %u %u %u\n", frame, x, y, a[0], a[1], a[2], b[0], b[1], b[2]);
                        }
                    }
                }
                for (int i = 0; i < 2; ++i) {
                    for (int y = 0; y < 64; ++y) {
                        for (int x = 0; x < 64; ++x) {
                            uint8_t t[4];
                            glowTexel(uint32_t(x) / 8, uint32_t(y) / 8, t);
                            const float tint = MATERIAL_COLOR.w * float(SPRITE_COLOR >> 24) / 255.0f * (i ? float(maskAlpha(uint32_t(x) / 8)) / 255.0f : 1.0f);
                            const uint8_t* p = px + size_t(230 + y) * img.rowBytes + size_t((i ? 110 : 20) + x) * 4;
                            for (int c = 0; c < 3; ++c) {
                                const float color = float(t[c]) / 255.0f * (&MATERIAL_COLOR.x)[c] * float((SPRITE_COLOR >> (8 * c)) & 255u) / 255.0f;
                                const float want = yr::min(color * tint + CLEAR[c] * (1.0f - float(t[3]) / 255.0f * tint), 1.0f) * 255.0f;
                                const int diff = std::abs(int(p[c]) - int(std::lround(want)));
                                maxGlow = yr::max(maxGlow, diff);
                                if (diff > TOLERANCE && ++fails <= 8) { YR_LOG("[pma2d] f%u glow %d (%d,%d) c%d got %u want %.1f\n", frame, i, x, y, c, p[c], want); }
                            }
                        }
                    }
                }
                bool all = true;
                for (uint32_t n : drawn) { all = all && n > 500; }
                YR_LOG("[pma2d] f%u pair max %d, glow max %d, failed %u, drawn %u %u %u masked %u %u %u\n", frame, maxPair, maxGlow, fails,
                       drawn[0], drawn[1], drawn[2], drawn[3], drawn[4], drawn[5]);
                return fails == 0 && all;
            }

        private:
            static uint8_t maskAlpha(uint32_t x) { return uint8_t(255 - x * 25); }

            bool addSprite(uint32_t i, SpriteMode mode, const Texture& texture, const Mask2D* mask, const Sprite& s) {
                if (!spriteMats[i].create(pipe, mode) || !spriteMats[i].setTexture(&texture, &nearest) || !spriteMats[i].setColor(MATERIAL_COLOR) ||
                    !spriteMats[i].setMask(mask) || !sprites[i].update(&s, 1)) {
                    return false;
                }
                sprites[i].apply(&spriteItems[i]);
                spriteItems[i].setMaterial(&spriteMats[i]);
                return scene.add(&spriteItems[i]);
            }

            PassGraph* target = nullptr;
            SpritePipeline pipe;
            Texture textures[4];   // STRAIGHT, PRE, GLOW, 마스크
            Sampler nearest;
            TileSet set;
            SpriteMaterial spriteMats[6];
            SpriteBatch sprites[6];
            RenderItem2D<> spriteItems[6];
            NineSliceMaterial nineMats[4];
            NineSliceRenderer nines[4];
            TileMapRenderer maps[4];
            Scene2D<> scene;
            View2D view;
        };
    }

    GpuTestBlock* createPma2DBlock() { return new Pma2DBlock(); }
}
