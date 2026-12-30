// effectstrip 블록(spec-68 FX2a): 이펙트의 띠(EffectStripBatch2D). 640x360, 바탕 (32, 64, 96). 칸마다 이미터를 움직여 띠를 만들고 멈춘 채 그립니다.
//   A (20, 20)   곧은 반투명 띠 190 × 20, 점 20 개: 안쪽 픽셀이 모두 한 번 칠한 값, 밖은 바탕
//   B (20, 60)   물결 띠(매끈하게 나눔): 두 번 칠한 픽셀이 없고, 가운데 줄에 빈틈이 없음
//   C (20, 160)  구간 하나에서 폭이 10 → 60: 그림의 u·v 가 자리에서 셈한 값
//   D (20, 240)  되풀이 40 px: 앞의 점이 사라진 뒤에도 u 가 간 거리에서 셈한 값
//   E (300, 20)  칼자국: 제자리에서 90° 돌린 고리 조각, 한 번씩만 칠해짐
//   F (300, 140) 트레일의 머리가 이미터 자리까지, 그친 뒤에는 마지막 점까지
//   G (300, 240) 급히 되돌아가는 띠(이음 길이의 상한), 점 하나(안 그려짐), 빈 띠
//   H (460, 20)  녹음을 켠 띠: 반쯤 사라짐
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
        constexpr uint32_t STRIPS = 11, TEX = 64;
        const int BACK[3] = { 32, 64, 96 };

        class EffectStripBlock final : public GpuTestBlock {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = float(BACK[i]) / 255.0f; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            bool setup(PassGraph& node) override {
                uint8_t ramp[TEX * TEX * 4];
                for (uint32_t i = 0; i < TEX * TEX; ++i) {
                    ramp[i * 4] = uint8_t((i % TEX) * 4);
                    ramp[i * 4 + 1] = uint8_t((i / TEX) * 4);
                    ramp[i * 4 + 2] = 0;
                    ramp[i * 4 + 3] = 255;
                }
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = to.height = TEX;
                to.data = ramp;
                texture = Graphics::createTexture(to);
                SamplerCreationOptions so;
                sampler = Graphics::createSampler(so);   // 선형, CLAMP
                if (!texture || !sampler || !pipe.create()) { return report("resources"); }

                // A
                Case a;
                a.d.size = 20.0f;
                a.coat();
                if (!begin(0, a, vec3(20, 30, 0))) { return false; }
                move(0, vec3(220.5f, 30, 0), 10);
                // B: 위상 0 ~ 4π, 높이 25.
                Case b;
                b.coat();
                b.draw.smooth = 4;
                b.d.size = 12.0f;
                if (!begin(1, b, wave(0))) { return false; }
                for (uint32_t i = 1; i <= 100; ++i) { move(1, wave(float(i) / 100.0f), 1); }
                // C: 1 초에 200 px 가며 처음과 끝에 하나씩.
                Case c;
                const EffectKey grow[2] = { { 0.0f, 10.0f }, { 1.0f, 60.0f } };
                c.d.size = EffectValue::curve(grow, 2);
                c.d.perDistance = 0.0f;
                c.d.loop = false;
                c.ends = true;
                c.draw.smooth = 1;
                c.textured = true;
                if (!begin(2, c, vec3(20, 195, 0))) { return false; }
                players[2].setPosition(vec3(220, 195, 0));
                players[2].update(1000 * MS);
                // D: 앞의 70 px 에 난 것은 사라짐(수명 1 초, 100 px/s 로 200 px 뒤 0.75 초 더).
                Case d;
                d.d.size = 20.0f;
                d.d.life = 2.5f;
                d.draw.tile = 40.0f;
                d.draw.smooth = 3;
                d.textured = true;
                if (!begin(3, d, vec3(20, 260, 0))) { return false; }
                for (uint32_t i = 1; i <= 20; ++i) { move(3, vec3(20.0f + 10.02f * float(i), 260, 0), 1); }
                players[3].update(1250 * MS);
                // E
                Case e;
                e.coat();
                e.d.size = 1.0f;
                e.d.perDistance = 0.0f;
                e.d.rate = 100.0f;
                e.d.edged = true;
                e.d.edgeA = vec3(20, 0, 0);
                e.d.edgeB = vec3(70, 0, 0);
                e.draw.smooth = 4;
                e.draw.trail = true;
                if (!begin(4, e, vec3(310, 25, 0))) { return false; }
                players[4].setAngle(1.5707963f);
                players[4].update(104 * MS);
                // F: 점은 30 px 마다, 머리는 80 px 까지. 아래 것은 그침(60 px 까지).
                for (uint32_t k = 0; k < 2; ++k) {
                    Case f;
                    f.coat();
                    f.d.perDistance = 1.0f / 30.0f;
                    f.d.size = 10.0f;
                    f.start = true;
                    f.draw.trail = true;
                    if (!begin(5 + k, f, vec3(310, 150.0f + 30.0f * float(k), 0))) { return false; }
                    move(5 + k, vec3(390, 150.0f + 30.0f * float(k), 0), 1);
                }
                players[6].stop();
                // G
                Case g;
                g.coat();
                g.d.perDistance = 0.02f;
                g.d.size = 10.0f;
                g.start = true;
                if (!begin(7, g, vec3(310, 260, 0))) { return false; }
                move(7, vec3(410.5f, 260, 0), 1);
                move(7, vec3(310, 262, 0), 1);
                if (!begin(8, g, vec3(330, 320, 0))) { return false; }   // 점 하나
                g.start = false;
                if (!begin(9, g, vec3(380, 320, 0))) { return false; }   // 빈 띠
                // H
                Case h;
                h.d.size = 100.0f;
                h.dissolve = 0.5f;
                if (!begin(10, h, vec3(470, 80, 0))) { return false; }
                move(10, vec3(610.5f, 80, 0), 1);

                if (!refresh()) { return report("batches"); }
                for (uint32_t i = 0; i < STRIPS; ++i) { if (!scene.add(&items[i])) { return report("item"); } }
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { return report("view"); }
                return true;
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.result != GfxResult::OK || img.format != TextureFormat::RGBA8_UNORM || img.width != 640 || img.height != 360) { YR_LOG("[effectstrip] f%u readback %u\n", frame, unsigned(img.result)); return false; }
                px = static_cast<const uint8_t*>(img.data);
                row = img.rowBytes;
                const float pi = 3.14159265f;
                bool ok = true;
                // A: 첫 점은 10 px 뒤.
                Count n = count(10, 10, 240, 50);
                ok = want("A straight, each pixel painted once", n.once == 190 * 20 && n.other == 0, n) && ok;
                // B
                n = count(10, 52, 240, 150);
                uint32_t holes = 0;
                for (uint32_t i = 2; i < 990; ++i) {   // 마지막 점은 끝에서 10 px 안쪽
                    const vec3 p = wave(0.05f + float(i) / 1000.0f * 0.9f);
                    if (kind(int(p.x), int(p.y)) != 1) { ++holes; }
                }
                ok = want("B curved, never painted twice, no gap on the center line", n.other == 0 && holes == 0 && n.once > 2500, n) && ok;
                // C·D: 그림의 u·v.
                float worst[2] = {};
                for (int x = 24; x < 216; ++x) {
                    const float t = (float(x) + 0.5f - 20.0f) / 200.0f, w = 10.0f + 50.0f * t;
                    for (int y = 165; y < 225; ++y) {
                        const float v = (float(y) + 0.5f - 195.0f) / w + 0.5f;
                        if (v < 0.1f || v > 0.9f) { continue; }
                        worst[0] = yr::max(worst[0], yr::max(std::fabs(at(x, y)[0] - texel(t)), std::fabs(at(x, y)[1] - texel(v))));
                    }
                }
                ok = want("C uv across a widening segment", worst[0] <= 4.0f, worst[0]) && ok;
                uint32_t gone = 0, seen = 0;
                for (int x = 21; x < 219; ++x) {
                    const uint8_t* p = at(x, 260);
                    if (p[2] == BACK[2]) { ++gone; continue; }
                    ++seen;
                    const float u = (float(x) + 0.5f - 30.0f) / 40.0f, f = u - std::floor(u);   // 첫 점은 10 px 뒤
                    if (f < 0.05f || f > 0.95f) { continue; }
                    worst[1] = yr::max(worst[1], std::fabs(p[0] - texel(f)));
                }
                YR_LOG("[effectstrip] D gone %u seen %u\n", gone, seen);
                ok = want("D tiles stay in place after the tail died", worst[1] <= 4.0f && gone > 40 && seen > 60, worst[1]) && ok;
                // E: 반지름 20 ~ 70 의 1/4 고리(첫 점은 10 ms 뒤 = 8.65°, 머리는 90°).
                n = count(300, 10, 400, 110);
                const float area = pi * (70.0f * 70.0f - 20.0f * 20.0f) * (90.0f - 8.65f) / 360.0f;
                ok = want("E blade arc, area and one coat", std::fabs(float(n.once) - area) < area * 0.02f && n.other == 0, n) && ok;
                // F
                n = count(300, 140, 420, 160);
                ok = want("F trail reaches the emitter", n.once == 80 * 10 && n.other == 0, n) && ok;
                n = count(300, 170, 420, 190);
                ok = want("F stopped trail ends at its last point", n.once == 60 * 10 && n.other == 0, n) && ok;
                // G: 이음이 폭 × MITER / 2 = 10 px 넘게 튀어나가지 않음.
                n = count(300, 230, 460, 300);
                const Count far = count(422, 230, 460, 300);
                ok = want("G sharp turn stays bounded", n.once + n.other > 900 && far.once + far.other == 0, n) && ok;
                n = count(300, 302, 460, 350);
                ok = want("G one point and none draw nothing", n.once + n.other == 0 && batches[8].count() == 0 && batches[9].count() == 0, n) && ok;
                // H
                n = count(470, 30, 610, 130);
                const float left = float(n.once + n.other) / (100.0f * 140.0f);
                ok = want("H dissolve removes about half", left > 0.3f && left < 0.75f, left) && ok;
                return ok;
            }

        private:
            struct Case {
                EffectEmitterDesc d;
                EffectStripDraw2D draw;
                bool textured = false, start = false, ends = false;
                float dissolve = 0.0f;
                Case() {
                    d.maxParticles = 128;
                    d.life = 100.0f;
                    d.loop = true;
                    d.perDistance = 0.1f;
                    d.strip = true;
                }
                /// 흰색 반투명, 나누지 않음.
                void coat() {
                    d.color = vec4(1, 1, 1, 0.5f);
                    draw.smooth = 1;
                }
            };
            struct Count { uint32_t once = 0, other = 0; };

            static vec3 wave(float t) { return vec3(20.0f + 200.0f * t, 100.0f + 25.0f * std::sin(t * 12.566371f), 0); }
            /// 램프 텍스처를 자리 t(0~1)에서 선형으로 읽은 값.
            static float texel(float t) { return clamp(t * float(TEX) - 0.5f, 0.0f, float(TEX - 1)) * 4.0f; }

            bool begin(uint32_t i, const Case& c, const vec3& from) {
                EffectBuilder b;
                const uint32_t e = b.emitter(c.d);
                if (c.start || c.ends) { b.burst(e, 0, 1); }
                if (c.ends) { b.burst(e, c.d.durationNs, 1); }
                if (c.dissolve > 0.0f) { b.dissolveOverLife(e, c.dissolve); }
                if (b.build(&effects[i]) != EffectBuilder::Result::OK) { return report("effect"); }
                players[i].setEffect(&effects[i]);
                players[i].setPosition(from);
                draws[i] = c.draw;
                EffectSurface2D s;
                s.strip = true;
                s.dissolve = c.dissolve > 0.0f;
                if (c.textured && !materials[i].setTexture(&texture, &sampler)) { return report("texture"); }
                if (!materials[i].create(pipe, s)) { return report("material"); }
                items[i].setMaterial(&materials[i]);
                if (!players[i].play(i + 1)) { return report("play"); }
                players[i].update(0);
                return true;
            }
            void move(uint32_t i, const vec3& to, uint32_t steps) {
                const vec3 from = players[i].position();
                for (uint32_t k = 1; k <= steps; ++k) {
                    players[i].setPosition(lerp(from, to, float(k) / float(steps)));
                    players[i].update(100 * MS);
                }
            }
            bool refresh() {
                for (uint32_t i = 0; i < STRIPS; ++i) {
                    if (!batches[i].update(players[i], 0, draws[i])) { return false; }
                    batches[i].apply(&items[i]);
                }
                return true;
            }

            const uint8_t* at(int x, int y) const { return px + size_t(y) * row + size_t(x) * 4; }
            /// 0 바탕, 1 흰색 반투명 한 번, 2 그 밖.
            int kind(int x, int y) const {
                const uint8_t* p = at(x, y);
                int same = 0, once = 0;
                for (int c = 0; c < 3; ++c) {
                    if (std::abs(int(p[c]) - BACK[c]) <= 1) { ++same; }
                    if (std::abs(float(p[c]) - (128.0f + float(BACK[c]) * 127.0f / 255.0f)) <= 1.5f) { ++once; }
                }
                return same == 3 ? 0 : once == 3 ? 1 : 2;
            }
            Count count(int x0, int y0, int x1, int y1) const {
                Count n;
                for (int y = y0; y < y1; ++y) {
                    for (int x = x0; x < x1; ++x) {
                        const int k = kind(x, y);
                        if (k == 1) { ++n.once; }
                        else if (k == 2) { ++n.other; }
                    }
                }
                return n;
            }
            static bool want(const char* what, bool ok, const Count& n) {
                YR_LOG("[effectstrip] %s: %s (once %u other %u)\n", ok ? "ok" : "FAILED", what, n.once, n.other);
                return ok;
            }
            static bool want(const char* what, bool ok, float got) {
                YR_LOG("[effectstrip] %s: %s (%.2f)\n", ok ? "ok" : "FAILED", what, double(got));
                return ok;
            }
            static bool report(const char* what) {
                YR_LOG("[effectstrip] %s (result %u)\n", what, unsigned(Graphics::lastResult()));
                return false;
            }

            SpritePipeline pipe;
            Scene2D<> scene;
            View2D view;
            Texture texture;
            Sampler sampler;
            Effect effects[STRIPS];
            EffectPlayer players[STRIPS];
            EffectStripDraw2D draws[STRIPS];
            EffectMaterial2D materials[STRIPS];
            EffectStripBatch2D batches[STRIPS];
            RenderItem2D<> items[STRIPS];
            const uint8_t* px = nullptr;
            size_t row = 0;
        };
    }

    GpuTestBlock* createEffectStripBlock() { return new EffectStripBlock(); }
}
#endif // YR_EFFECT
