// effectsub 블록(spec-68 FX2d): 하위 이미터의 그림. 640x360, 바탕 (32, 64, 96). 부모는 그리지 않습니다.
//   A 부모 셋이 (20, 40 / 80 / 120)에서 함께 오른쪽 200 px/s 로 0.52 초 — 꼬리의 점이 한 목록에 섞여 있음. 폭 10, 점은 20 px 마다.
//     앞의 둘은 살아 있어 꼬리가 부모(104 px)까지, 셋째는 0.35 초(70 px)에 죽어 마지막 점(60 px)까지이고 그 자리에 20 × 20 네모
//   B 엇갈리는 부모 둘: (300, 40) 에서 45° 아래로, (300, 210) 에서 45° 위로 — 저마다 제 줄만, 서로 잇는 것이 없음
#if defined(YR_EFFECT)
#include "yr_gputest.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/effect/yr_effect.h"
#include "../../src/effect/yr_effect_strip2d.h"
#include "../../src/scene/yr_sprite.h"

#include <cmath>
#include <cstdlib>

namespace yr {
    namespace {
        constexpr uint64_t MS = 1000000;
        const int BACK[3] = { 32, 64, 96 };

        class EffectSubBlock final : public GpuTestBlock {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = float(BACK[i]) / 255.0f; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            bool setup(PassGraph& node) override {
                for (uint32_t k = 0; k < 2; ++k) {
                    const uint32_t parents = k ? 2 : 3;
                    EffectBuilder b;
                    for (uint32_t i = 0; i < parents; ++i) {
                        EffectEmitterDesc d;
                        d.maxParticles = 1;
                        d.speed = 200.0f;
                        d.life = !k && i == 2 ? 0.35f : 10.0f;
                        d.center = k ? vec3(300, i ? 210.0f : 40.0f, 0) : vec3(20, 40.0f + 40.0f * float(i), 0);
                        if (k) { d.direction = i ? -0.78539816f : 0.78539816f; }
                        b.burst(b.emitter(d), 0, 1);
                    }
                    EffectEmitterDesc c;
                    c.maxParticles = 128;
                    c.life = 10.0f;
                    c.color = vec4(1, 1, 1, 0.5f);
                    c.size = 10.0f;
                    c.strip = true;
                    tail[k] = b.emitter(c);
                    c.strip = false;
                    c.size = 20.0f;
                    const uint32_t square = b.emitter(c);
                    for (uint32_t i = 0; i < parents; ++i) {
                        EffectSubEmitter r;
                        r.on = EffectSubEvent::DISTANCE;
                        r.emitter = tail[k];
                        r.perDistance = 0.05f;
                        b.subEmitter(i, r);
                        r.on = EffectSubEvent::DEATH;
                        r.emitter = square;
                        b.subEmitter(i, r);
                    }
                    if (b.build(&effects[k]) != EffectBuilder::Result::OK) { return report("effect"); }
                    players[k].setEffect(&effects[k]);
                    if (!players[k].play(1)) { return report("play"); }
                    for (uint32_t n = 0; n < 40; ++n) { players[k].update(13 * MS); }
                }
                EffectSurface2D s;
                if (!pipe.create() || !squareMaterial.create(pipe, s)) { return report("resources"); }
                s.strip = true;
                if (!tailMaterial.create(pipe, s)) { return report("material"); }
                EffectStripDraw2D draw;
                draw.smooth = 1;
                draw.trail = true;
                for (uint32_t k = 0; k < 2; ++k) {
                    if (!strips[k].update(players[k], tail[k], draw)) { return report("strip"); }
                    items[k].setMaterial(&tailMaterial);
                    strips[k].apply(&items[k]);
                }
                if (!squares.update(players[0], tail[0] + 1)) { return report("squares"); }
                items[2].setMaterial(&squareMaterial);
                squares.apply(&items[2]);
                for (RenderItem2D<>& i : items) { if (!scene.add(&i)) { return report("item"); } }
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { return report("view"); }
                return true;
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.result != GfxResult::OK || img.format != TextureFormat::RGBA8_UNORM || img.width != 640 || img.height != 360) { YR_LOG("[effectsub] f%u readback %u\n", frame, unsigned(img.result)); return false; }
                px = static_cast<const uint8_t*>(img.data);
                row = img.rowBytes;
                bool ok = want("A tail reaches the live parent", box(20, 35, 124, 45, 5, 25, 280, 60));
                ok = want("A second tail, not joined to the first", box(20, 75, 124, 85, 5, 60, 280, 100)) && ok;
                ok = want("A dead parent: tail ends at its last point", box(20, 115, 80, 125, 5, 100, 80, 145)) && ok;
                ok = want("A child square where the parent died", box(80, 110, 100, 130, 80, 100, 280, 145)) && ok;
                // B: 가로 73.5 px 까지. 두 줄은 만나지 않음(아래로 113, 위로 137).
                uint32_t gaps = 0, stray = 0;
                for (int y = 20; y < 230; ++y) {
                    for (int x = 285; x < 400; ++x) {
                        const float dx = float(x) + 0.5f - 300.0f;
                        const float down = std::fabs(dx - (float(y) + 0.5f - 40.0f)) * 0.70710678f, up = std::fabs(dx - (210.0f - float(y) - 0.5f)) * 0.70710678f;
                        const bool inside = dx > 6.0f && dx < 67.0f;
                        const int k = kind(x, y);
                        if (inside && (down < 4.0f || up < 4.0f)) { if (k != 1) { ++gaps; } }
                        else if (down > 6.0f && up > 6.0f && k != 0) { ++stray; }
                        else if ((dx < -5.0f || dx > 79.0f) && k != 0) { ++stray; }
                    }
                }
                YR_LOG("[effectsub] B gaps %u stray %u\n", gaps, stray);
                ok = want("B two diagonal tails, nothing between them", gaps == 0 && stray == 0) && ok;
                return ok;
            }

        private:
            /// 0 바탕, 1 흰색 반투명 한 번, 2 그 밖.
            int kind(int x, int y) const {
                const uint8_t* p = px + size_t(y) * row + size_t(x) * 4;
                int same = 0, once = 0;
                for (int c = 0; c < 3; ++c) {
                    if (std::abs(int(p[c]) - BACK[c]) <= 1) { ++same; }
                    if (std::fabs(float(p[c]) - (128.0f + float(BACK[c]) * 127.0f / 255.0f)) <= 1.5f) { ++once; }
                }
                return same == 3 ? 0 : once == 3 ? 1 : 2;
            }
            /// 칸 [ax0, ax1) × [ay0, ay1) 안에서 상자 [x0, x1) × [y0, y1) 만 한 번 칠해짐.
            bool box(int x0, int y0, int x1, int y1, int ax0, int ay0, int ax1, int ay1) const {
                uint32_t wrong = 0;
                for (int y = ay0; y < ay1; ++y) {
                    for (int x = ax0; x < ax1; ++x) { if (kind(x, y) != (x >= x0 && x < x1 && y >= y0 && y < y1 ? 1 : 0)) { ++wrong; } }
                }
                if (wrong) { YR_LOG("[effectsub] %u wrong pixels\n", wrong); }
                return wrong == 0;
            }
            static bool want(const char* what, bool ok) {
                YR_LOG("[effectsub] %s: %s\n", ok ? "ok" : "FAILED", what);
                return ok;
            }
            static bool report(const char* what) {
                YR_LOG("[effectsub] %s (result %u)\n", what, unsigned(Graphics::lastResult()));
                return false;
            }

            SpritePipeline pipe;
            Scene2D<> scene;
            View2D view;
            Effect effects[2];
            EffectPlayer players[2];
            uint32_t tail[2] = {};
            EffectMaterial2D tailMaterial, squareMaterial;
            EffectStripBatch2D strips[2];
            EffectBatch2D squares;
            RenderItem2D<> items[3];
            const uint8_t* px = nullptr;
            size_t row = 0;
        };
    }

    GpuTestBlock* createEffectSubBlock() { return new EffectSubBlock(); }
}
#endif // YR_EFFECT
