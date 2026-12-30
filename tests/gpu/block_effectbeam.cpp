// effectbeam 블록(spec-68 FX2c): 빔과 번개(EffectStripDraw2D::beam). 640x360, 바탕 (32, 64, 96).
//   곧은 빔 — 흰색 반투명, 픽셀마다 한 번씩만 칠해짐
//     A (20, 30)   end (200, 0), 폭 20 | B (30, 60) 90° 돌린 이미터, end (100, 0), 폭 10 → 아래로 | C (60, 100) 표적 (220, 100), 폭 10(end 는 안 봄)
//     D (20, 200)  흐르는 무늬: 시작에서 잰 거리로 CPU 가 센 값
//   번개 — 불투명, 가로 320 px, 점 17 개(20 px 마다), 흔들림 12 px, 50 ms 마다 새로. 세로줄마다 가운데와 굵기를 잼
//     E 70 ms | F 같은 시드 95 ms(다섯 걸음) = E | G 30 ms ≠ E | H 다른 시드 ≠ E | I 점마다 굵기 → 굽이는 E 그대로
//     J 흔들림 없이 굵기만: 굵기가 [0.2, 1]배 안에서 바뀜 | K 흔들리는 빔의 무늬: 시작에서 곧게 잰 거리로 세므로 J 자리의 x 만으로 정해짐
//   안 그려짐: 길이 0. 틀린 칸은 거절하고 앞의 내용 그대로(알림은 일부러 냄).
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
#include <limits>

namespace yr {
    namespace {
        constexpr uint64_t MS = 1000000;
        constexpr uint32_t TEX = 64;
        constexpr int LEFT = 300, LENGTH = 320;
        constexpr float TAU = 6.2831853f, JITTER = 12.0f;
        const int BACK[3] = { 32, 64, 96 };
        enum Beam : uint32_t { A, B, C, D, E, F, G, H, I, J, K, ZERO, BEAMS };

        class EffectBeamBlock final : public GpuTestBlock {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = float(BACK[i]) / 255.0f; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            bool setup(PassGraph& node) override {
                for (uint32_t i = 0; i < TEX * TEX; ++i) {   // 0: u·v 로 바뀜, 1: u 로만
                    const float u = (float(i % TEX) + 0.5f) / float(TEX), v = (float(i / TEX) + 0.5f) / float(TEX);
                    put(0, i, 0.5f + 0.4f * std::sin(TAU * u), 0.5f + 0.4f * std::cos(TAU * v), 0.5f + 0.4f * std::sin(TAU * (u + v)));
                    put(1, i, 0.6f + 0.35f * std::sin(TAU * u), 0.6f + 0.35f * std::cos(TAU * u), 0.9f);
                }
                for (uint32_t i = 0; i < 2; ++i) {
                    TextureCreationOptions to;
                    to.format = TextureFormat::RGBA8_UNORM;
                    to.width = to.height = TEX;
                    to.data = texels[i];
                    textures[i] = Graphics::createTexture(to);
                    if (!textures[i]) { return report("textures"); }
                }
                if (!pipe.create()) { return report("pipeline"); }

                EffectStripDraw2D d;
                d.beam = true;
                d.smooth = 1;   // 꺾인 선(JSON 빔의 기본)
                d.end = vec3(200, 0, 0);
                if (!begin(A, vec3(20, 30, 0), 20, 0.5f, d, 1, 16, 1)) { return false; }
                d.end = vec3(100, 0, 0);
                players[B].setAngle(TAU * 0.25f);
                if (!begin(B, vec3(30, 60, 0), 10, 0.5f, d, 1, 16, 1)) { return false; }
                players[C].setTarget(vec3(220, 100, 0));
                if (!begin(C, vec3(60, 100, 0), 10, 0.5f, d, 1, 16, 1)) { return false; }
                d.end = vec3(200, 0, 0);
                if (!begin(D, vec3(20, 200, 0), 40, 1, d, 1, 700, 1)) { return false; }

                d.end = vec3(float(LENGTH), 0, 0);
                d.points = 17;
                d.jitter = JITTER;
                if (!begin(E, start(E), 4, 1, d, 7, 70, 1) || !begin(F, start(F), 4, 1, d, 7, 95, 5) || !begin(G, start(G), 4, 1, d, 7, 30, 1) ||
                    !begin(H, start(H), 4, 1, d, 8, 70, 1) || !begin(K, start(K), 4, 1, d, 7, 70, 1)) { return false; }
                d.widthJitter = 0.6f;
                if (!begin(I, start(I), 8, 1, d, 7, 70, 1)) { return false; }
                d.widthJitter = 0.8f;
                d.jitter = 0.0f;
                if (!begin(J, start(J), 30, 1, d, 7, 70, 1)) { return false; }
                d.end = vec3(0, 0, 0);
                if (!begin(ZERO, vec3(400, 340, 0), 20, 1, d, 1, 16, 1)) { return false; }

                rejected = rejects();
                for (uint32_t i = 0; i < BEAMS; ++i) { if (!scene.add(&items[i])) { return report("item"); } }
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { return report("view"); }
                return true;
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.result != GfxResult::OK || img.format != TextureFormat::RGBA8_UNORM || img.width != 640 || img.height != 360) { YR_LOG("[effectbeam] f%u readback %u\n", frame, unsigned(img.result)); return false; }
                px = static_cast<const uint8_t*>(img.data);
                row = img.rowBytes;
                bool ok = want("wrong fields are refused and keep the last content", rejected, 0);
                ok = want("a beam of no length draws nothing", batches[ZERO].count() == 0, 0) && ok;
                ok = want("A straight beam", covers(10, 10, 235, 50, 20, 20, 220, 40), 0) && ok;
                ok = want("B end turns with the emitter", covers(10, 52, 50, 172, 25, 60, 35, 160), 0) && ok;
                ok = want("C target replaces end", covers(52, 80, 260, 120, 60, 95, 220, 105), 0) && ok;

                const vec4 offset = EffectScroll2D::offset(surfaceOf(D).scroll.rate(), players[D].time());
                float worst = 0.0f;
                for (int y = 181; y < 219; ++y) {
                    for (int x = 21; x < 219; ++x) {
                        float w[3];
                        read(0, (float(x) + 0.5f - 20.0f) / 56.0f - offset.x, (float(y) + 0.5f - 200.0f) / 40.0f - offset.y, w);
                        for (int c = 0; c < 3; ++c) { worst = yr::max(worst, std::fabs(float(at(x, y)[c]) - w[c])); }
                    }
                }
                ok = want("D pattern flows by the distance from the start", worst <= 3.0f, worst) && ok;

                // 세로줄마다 칠한 범위.
                for (uint32_t i = E; i <= K; ++i) { measure(i); }
                for (uint32_t i : { uint32_t(E), uint32_t(G), uint32_t(H) }) {
                    float most = 0.0f;
                    for (int x = 0; x < LENGTH; ++x) { most = yr::max(most, std::fabs(center[i][x])); }
                    ok = want("bends stay within jitter, no gap", !gaps[i] && most > 4.0f && most <= JITTER + 1.5f, most) && ok;
                    ok = want("both ends stay", std::fabs(center[i][0]) <= 1.5f && std::fabs(center[i][LENGTH - 1]) <= 1.5f, yr::max(std::fabs(center[i][0]), std::fabs(center[i][LENGTH - 1]))) && ok;
                }
                ok = want("F same seed and step: same shape", apart(E, F) == 0.0f, apart(E, F)) && ok;
                ok = want("G another step: another shape", apart(E, G) > 4.0f, apart(E, G)) && ok;
                ok = want("H another seed: another shape", apart(E, H) > 4.0f, apart(E, H)) && ok;
                ok = want("I width jitter keeps the bends", !gaps[I] && apart(E, I) <= 2.0f, apart(E, I)) && ok;

                float thin = 1000.0f, thick = 0.0f, off = 0.0f, bent = 0.0f;
                for (int x = 0; x < LENGTH; ++x) {
                    thin = yr::min(thin, height[J][x]);
                    thick = yr::max(thick, height[J][x]);
                    off = yr::max(off, std::fabs(center[J][x]));
                    if (x % 20 > 1 && x % 20 < 18) { bent = yr::max(bent, std::fabs(height[J][x - 1] + height[J][x + 1] - 2.0f * height[J][x])); }   // 점 사이는 곧게 이어짐
                }
                YR_LOG("[effectbeam] J width %.0f ~ %.0f, center off %.1f, step change %.0f\n", double(thin), double(thick), double(off), double(bent));
                ok = want("J widths differ point by point, within [0.2, 1]", !gaps[J] && thin >= 5.0f && thick <= 31.0f && thick - thin > 12.0f && off <= 1.0f && bent <= 4.0f, thick - thin) && ok;

                const vec4 flow = EffectScroll2D::offset(surfaceOf(K).scroll.rate(), players[K].time());
                worst = 0.0f;
                for (int x = 2; x < LENGTH - 2; ++x) {
                    float w[3];
                    read(1, (float(x) + 0.5f) / 80.0f - flow.x, 0.5f, w);
                    const uint8_t* p = at(LEFT + x, int(std::floor(start(K).y + center[K][x])));
                    for (int c = 0; c < 3; ++c) { worst = yr::max(worst, std::fabs(float(p[c]) - w[c])); }
                }
                // 굽은 점의 이음이 이등분선을 따라 기울어 조금 어긋남(1 px 에 최대 7).
                ok = want("K pattern of a jittered beam does not slide", !gaps[K] && worst <= 8.0f, worst) && ok;
                return ok;
            }

        private:
            static vec3 start(uint32_t i) { return vec3(float(LEFT), 25.0f + 45.0f * float(i - E), 0); }

            EffectSurface2D surfaceOf(uint32_t i) const {
                EffectSurface2D s;
                s.strip = true;
                if (i == D || i == K) {
                    s.scroll.patternCount = 1;
                    s.scroll.patterns[0].texture = &textures[i == K];
                    s.scroll.patterns[0].tile = i == K ? vec2(80, 80) : vec2(56, 40);
                    s.scroll.patterns[0].speed = i == K ? vec2(130, 0) : vec2(50, -30);
                }
                return s;
            }

            /// 자리 from 에서 태어난 파티클 하나. ms 를 steps 번에 나눠 진행합니다. 자세·표적은 부르기 전에.
            bool begin(uint32_t i, const vec3& from, float size, float alpha, EffectStripDraw2D draw, uint64_t seed, uint32_t ms, uint32_t steps) {
                EffectBuilder b;
                EffectEmitterDesc d;
                d.maxParticles = 1;
                d.life = 100.0f;
                d.size = size;
                d.color = vec4(1, 1, 1, alpha);
                b.burst(b.emitter(d), 0, 1);
                if (b.build(&effects[i]) != EffectBuilder::Result::OK) { return report("effect"); }
                players[i].setEffect(&effects[i]);
                players[i].setPosition(from);
                if (!players[i].play(seed)) { return report("play"); }
                players[i].update(0);
                for (uint32_t k = 0; k < steps; ++k) { players[i].update(uint64_t(ms / steps) * MS); }
                if (!materials[i].create(pipe, surfaceOf(i))) { return report("material"); }
                items[i].setMaterial(&materials[i]);
                draw.scrollRate = surfaceOf(i).scroll.rate();
                if (!batches[i].update(players[i], 0, draw)) { return report("batch"); }
                batches[i].apply(&items[i]);
                return true;
            }

            /// 틀린 칸마다 false 이고 구간 수가 그대로인지.
            bool rejects() {
                const uint32_t before = batches[E].count();
                bool ok = before == 16;
                for (uint32_t k = 0; k < 7; ++k) {
                    EffectStripDraw2D d;
                    d.beam = k != 6;   // 6: 띠 이미터가 아닌데 빔도 아님
                    d.end = vec3(10, 0, 0);
                    if (k == 0) { d.points = 1; }
                    else if (k == 1) { d.points = EffectStripDraw2D::MAX_POINTS + 1; }
                    else if (k == 2) { d.jitter = -1.0f; }
                    else if (k == 3) { d.widthJitter = 1.5f; }
                    else if (k == 4) { d.widthJitter = -0.5f; }
                    else if (k == 5) { d.end.x = std::numeric_limits<float>::quiet_NaN(); }
                    if (batches[E].update(players[E], 0, d) || batches[E].count() != before) {
                        YR_LOG("[effectbeam] wrong field %u was taken\n", k);
                        ok = false;
                    }
                }
                return ok;
            }

            void put(uint32_t t, uint32_t i, float r, float g, float b) {
                const float v[4] = { r, g, b, 1.0f };
                for (int k = 0; k < 4; ++k) { texels[t][i * 4 + k] = uint8_t(v[k] * 255.0f + 0.5f); }
            }
            /// 무늬를 되풀이·선형으로 읽은 값(0~255).
            void read(uint32_t t, float u, float v, float* out) const {
                const float x = u * float(TEX) - 0.5f, y = v * float(TEX) - 0.5f;
                const int x0 = int(std::floor(x)), y0 = int(std::floor(y)), last = int(TEX) - 1;
                const float fx = x - float(x0), fy = y - float(y0);
                for (int c = 0; c < 3; ++c) { out[c] = 0.0f; }
                for (int k = 0; k < 4; ++k) {
                    const uint8_t* p = &texels[t][((((y0 + (k >> 1)) & last) * int(TEX)) + ((x0 + (k & 1)) & last)) * 4];
                    const float w = (k & 1 ? fx : 1.0f - fx) * (k >> 1 ? fy : 1.0f - fy);
                    for (int c = 0; c < 3; ++c) { out[c] += float(p[c]) * w; }
                }
            }

            const uint8_t* at(int x, int y) const { return px + size_t(y) * row + size_t(x) * 4; }
            bool untouched(int x, int y) const {
                const uint8_t* p = at(x, y);
                return std::abs(int(p[0]) - BACK[0]) <= 1 && std::abs(int(p[1]) - BACK[1]) <= 1 && std::abs(int(p[2]) - BACK[2]) <= 1;
            }
            /// 칸 [x0, x1) × [y0, y1) 안에서 상자 [bx0, bx1) × [by0, by1) 만 반투명 흰색으로 한 번 칠해짐.
            bool covers(int x0, int y0, int x1, int y1, int bx0, int by0, int bx1, int by1) const {
                uint32_t wrong = 0;
                for (int y = y0; y < y1; ++y) {
                    for (int x = x0; x < x1; ++x) {
                        if (x < bx0 || x >= bx1 || y < by0 || y >= by1) { if (!untouched(x, y)) { ++wrong; } continue; }
                        for (int c = 0; c < 3; ++c) { if (std::fabs(float(at(x, y)[c]) - (128.0f + float(BACK[c]) * 127.0f / 255.0f)) > 1.5f) { ++wrong; break; } }
                    }
                }
                if (wrong) { YR_LOG("[effectbeam] %u wrong pixels\n", wrong); }
                return wrong == 0;
            }
            /// 빔 i 의 세로줄마다 칠한 범위의 가운데(시작 줄에서)와 높이.
            void measure(uint32_t i) {
                const int y0 = int(start(i).y);
                gaps[i] = 0;
                for (int x = 0; x < LENGTH; ++x) {
                    int top = 1000, bottom = -1000;
                    for (int y = -20; y < 20; ++y) {
                        if (untouched(LEFT + x, y0 + y)) { continue; }
                        top = yr::min(top, y);
                        bottom = yr::max(bottom, y + 1);
                    }
                    if (top > bottom) {
                        ++gaps[i];
                        top = bottom = 0;
                    }
                    center[i][x] = float(top + bottom) * 0.5f;
                    height[i][x] = float(bottom - top);
                }
            }
            float apart(uint32_t a, uint32_t b) const {
                float most = 0.0f;
                for (int x = 0; x < LENGTH; ++x) { most = yr::max(most, std::fabs(center[a][x] - center[b][x])); }
                return most;
            }
            static bool want(const char* what, bool ok, float got) {
                YR_LOG("[effectbeam] %s: %s (%.2f)\n", ok ? "ok" : "FAILED", what, double(got));
                return ok;
            }
            static bool report(const char* what) {
                YR_LOG("[effectbeam] %s (result %u)\n", what, unsigned(Graphics::lastResult()));
                return false;
            }

            uint8_t texels[2][TEX * TEX * 4];
            SpritePipeline pipe;
            Scene2D<> scene;
            View2D view;
            Texture textures[2];
            Effect effects[BEAMS];
            EffectPlayer players[BEAMS];
            EffectMaterial2D materials[BEAMS];
            EffectStripBatch2D batches[BEAMS];
            RenderItem2D<> items[BEAMS];
            float center[BEAMS][LENGTH] = {}, height[BEAMS][LENGTH] = {};
            uint32_t gaps[BEAMS] = {};
            bool rejected = false;
            const uint8_t* px = nullptr;
            size_t row = 0;
        };
    }

    GpuTestBlock* createEffectBeamBlock() { return new EffectBeamBlock(); }
}
#endif // YR_EFFECT
