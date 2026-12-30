// effectscroll 블록(spec-68 FX2b): 마스크 안을 흐르는 무늬(EffectScroll2D). 640x360, 바탕 (32, 64, 96).
// 마스크 텍스처(색·알파가 자리마다 다름)와 되풀이 무늬 둘(하나는 알파도 다름)을 CPU 에서 같은 선형 읽기로 센 값과 픽셀마다 맞댑니다.
//   사각형 (가운데 70 + 100·i, 60 / 180, 0.7 초 뒤)
//     0 무늬 하나, 멈춤 | 1 흐름(음의 속도 포함) | 2 무늬 둘 | 3 색 띠 | 4 돌림 + 색 띠 | 5 뒤집은 컷 | 6 납작한 크기(결의 굵기는 같음)
//     7 일그러뜨리기: 0 과 다르되 밝기 차가 폭의 상한 안 | 8 녹음 0: 3 과 같은 식 | 9 녹음 0.5: 반쯤 사라짐
//   띠 (y 280~)
//     A 곧은 띠, 꼬리가 사라진 뒤: 태어난 자리에서 센 식 | B 물결 띠: 점마다의 간 거리로 센 식(가운데 줄과 그 위아래)
#if defined(YR_EFFECT)
#include "yr_gputest.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/effect/yr_effect.h"
#include "../../src/effect/yr_effect_strip2d.h"
#include "../../src/scene/yr_sprite.h"
#include "../../src/scene/yr_sprite_sheet.h"

#include <cmath>
#include <cstdlib>

namespace yr {
    namespace {
        constexpr uint64_t MS = 1000000;
        constexpr uint32_t QUADS = 10, STRIPS = 2, ALL = QUADS + STRIPS, TEX = 64;
        constexpr float TAU = 6.2831853f, DISTORT = 0.08f;
        const float BACK[3] = { 32, 64, 96 };

        class EffectScrollBlock final : public GpuTestBlock {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = BACK[i] / 255.0f; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            bool setup(PassGraph& node) override {
                // 0 마스크, 1 무늬(불투명), 2 무늬(알파도), 3 세모꼴 밝기(u 만).
                for (uint32_t i = 0; i < TEX * TEX; ++i) {
                    const float u = (float(i % TEX) + 0.5f) / float(TEX), v = (float(i / TEX) + 0.5f) / float(TEX);
                    put(0, i, 0.4f + 0.6f * u, 1.0f, 0.5f + 0.5f * v, 0.3f + 0.7f * v * u);
                    put(1, i, 0.5f + 0.4f * std::sin(TAU * u), 0.5f + 0.4f * std::cos(TAU * v), 0.5f + 0.4f * std::sin(TAU * (u + v)), 1.0f);
                    put(2, i, 0.6f + 0.4f * std::cos(TAU * v), 0.7f, 0.6f + 0.3f * std::sin(TAU * 2.0f * u), 0.6f + 0.4f * std::cos(TAU * (u - v)));
                    const float w = 1.0f - std::fabs(2.0f * u - 1.0f);
                    put(3, i, w, w, w, 1.0f);
                }
                for (uint32_t i = 0; i < 4; ++i) {
                    TextureCreationOptions to;
                    to.format = TextureFormat::RGBA8_UNORM;
                    to.width = to.height = TEX;
                    to.data = texels[i];
                    textures[i] = Graphics::createTexture(to);
                    if (!textures[i]) { return report("textures"); }
                }
                static const char SHEET[] = R"({"texture":"mask","sprites":{"flip":{"rect":[64,0,0,64]}}})";
                uint32_t line = 0;
                if (SpriteSheet::parse(SHEET, sizeof(SHEET) - 1, &sheet, &line) != SpriteSheet::Result::OK ||
                    sheet.attachTexture(&textures[0], TEX, TEX) != SpriteSheet::Result::OK || !pipe.create()) { return report("sheet, pipeline"); }

                for (uint32_t i = 0; i < QUADS; ++i) {
                    EffectBuilder b;
                    EffectEmitterDesc d;
                    d.center = centerOf(i);
                    d.life = 10.0f;
                    d.size = vec4(sizeOf(i).x, sizeOf(i).y, 0, 0);
                    d.rotation = i == 4 ? 0.5f : 0.0f;
                    const uint32_t e = b.emitter(d);
                    b.burst(e, 0, 1);
                    if (i >= 8) { b.dissolveOverLife(e, i == 9 ? 0.5f : 0.0f); }
                    if (b.build(&effects[i]) != EffectBuilder::Result::OK || !start(i)) { return report("quad"); }
                    players[i].update(700 * MS);
                    EffectDraw2D draw;
                    draw.scroll = true;
                    draw.scrollRate = surfaceOf(i).scroll.rate();
                    if (i == 5) { draw.sheet = &sheet; }
                    if (!quads[i].update(players[i], 0, draw)) { return report("batch"); }
                    quads[i].apply(&items[i]);
                }
                for (uint32_t k = 0; k < STRIPS; ++k) {
                    const uint32_t i = QUADS + k;
                    EffectBuilder b;
                    EffectEmitterDesc d;
                    d.maxParticles = 128;
                    d.life = k ? 100.0f : 2.0f;
                    d.loop = true;
                    d.perDistance = 0.1f;
                    d.strip = true;
                    d.size = k ? 16.0f : 40.0f;
                    b.emitter(d);
                    if (b.build(&effects[i]) != EffectBuilder::Result::OK) { return report("strip"); }
                    players[i].setPosition(along(k, 0));
                    if (!start(i)) { return report("strip"); }
                    for (uint32_t n = 1; n <= 100; ++n) {
                        players[i].setPosition(along(k, float(n) / 100.0f));
                        players[i].update(20 * MS);
                    }
                    if (!k) { players[i].update(700 * MS); }
                    EffectStripDraw2D draw;
                    draw.scrollRate = surfaceOf(i).scroll.rate();
                    if (!strips[k].update(players[i], 0, draw)) { return report("strip batch"); }
                    strips[k].apply(&items[i]);
                }
                for (uint32_t i = 0; i < ALL; ++i) { if (!scene.add(&items[i])) { return report("item"); } }
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { return report("view"); }
                return true;
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.result != GfxResult::OK || img.format != TextureFormat::RGBA8_UNORM || img.width != 640 || img.height != 360) { YR_LOG("[effectscroll] f%u readback %u\n", frame, unsigned(img.result)); return false; }
                const uint8_t* px = static_cast<const uint8_t*>(img.data);
                const size_t row = img.rowBytes;
                bool ok = true;
                static const char* const NAMES[QUADS] = { "one pattern", "scrolled", "two patterns", "gradient", "rotated", "flipped cut", "flat size", "distorted", "dissolve 0", "dissolve 0.5" };
                for (uint32_t i = 0; i < QUADS; ++i) {
                    const vec3 c = centerOf(i);
                    const vec2 size = sizeOf(i);
                    const float a = i == 4 ? 0.5f : 0.0f, cs = std::cos(a), sn = std::sin(a);
                    const vec4 offset = EffectScroll2D::offset(surfaceOf(i).scroll.rate(), 700 * MS);
                    float worst = 0.0f;
                    uint32_t pixels = 0, gone = 0;
                    for (int y = int(c.y) - 60; y < int(c.y) + 60; ++y) {
                        for (int x = int(c.x) - 60; x < int(c.x) + 60; ++x) {
                            const float dx = float(x) + 0.5f - c.x, dy = float(y) + 0.5f - c.y;
                            const vec2 p(cs * dx + sn * dy, cs * dy - sn * dx);
                            if (x < 0 || y < 0 || std::fabs(p.x) > size.x * 0.5f - 1.0f || std::fabs(p.y) > size.y * 0.5f - 1.0f) { continue; }
                            const float u = p.x / size.x + 0.5f;
                            const uint8_t* got = px + size_t(y) * row + size_t(x) * 4;
                            float want[3];
                            shade(i, vec2(i == 5 ? 1.0f - u : u, p.y / size.y + 0.5f), p, offset, want);
                            ++pixels;
                            if (std::abs(int(got[0]) - 32) + std::abs(int(got[1]) - 64) + std::abs(int(got[2]) - 96) <= 3) { ++gone; }
                            for (int k = 0; k < 3; ++k) { worst = yr::max(worst, std::fabs(float(got[k]) - want[k])); }
                        }
                    }
                    bool good = pixels > 2500 && worst <= 3.0f && gone < pixels / 10;
                    // 세모꼴 밝기의 기울기는 되풀이당 2, 옮기는 폭은 DISTORT 까지. 마스크를 곱하면 더 작아짐.
                    if (i == 7) { good = worst > 255.0f * 2.0f * DISTORT * 0.3f && worst <= 255.0f * 2.0f * DISTORT + 3.0f; }
                    if (i == 9) { good = gone > pixels / 5 && gone < pixels * 4 / 5; }
                    YR_LOG("[effectscroll] %s: %s (max diff %.2f, %u pixels, %u untouched)\n", good ? "ok" : "FAILED", NAMES[i], double(worst), pixels, gone);
                    ok = good && ok;
                }
                for (uint32_t k = 0; k < STRIPS; ++k) {
                    const uint32_t i = QUADS + k;
                    const EffectParticles& p = players[i].particles(0);
                    const float* path = p.column(EffectColumn::PATH);
                    const float* x = p.column(EffectColumn::POSITION_X);
                    const float* y = p.column(EffectColumn::POSITION_Y);
                    const vec4 offset = EffectScroll2D::offset(surfaceOf(i).scroll.rate(), players[i].time());
                    const uint32_t n = p.count();
                    float worst = 0.0f, least = 255.0f, most = 0.0f;
                    uint32_t pixels = 0;
                    for (uint32_t s = 1; s + 1 < n; ++s) {   // 점의 자리에서(그 픽셀의 가운데까지 옮긴 만큼도 셈)
                        const vec2 way(x[s + 1] - x[s - 1], y[s + 1] - y[s - 1]);
                        const float length = std::sqrt(way.x * way.x + way.y * way.y);
                        for (int side = k ? -4 : -15; side <= (k ? 4 : 15); side += k ? 4 : 5) {
                            const int qx = int(std::floor(x[s])), qy = int(std::floor(y[s])) + side;
                            const float dx = float(qx) + 0.5f - x[s], dy = float(qy) + 0.5f - y[s];
                            const vec2 at(path[s] + (dx * way.x + dy * way.y) / length, (dy * way.x - dx * way.y) / length);
                            float want[3];
                            shade(i, vec2(0.5f, 0.5f), at, offset, want);
                            const uint8_t* got = px + size_t(qy) * row + size_t(qx) * 4;
                            for (int c = 0; c < 3; ++c) { worst = yr::max(worst, std::fabs(float(got[c]) - want[c])); }
                            least = yr::min(least, want[0]);
                            most = yr::max(most, want[0]);
                            ++pixels;
                        }
                    }
                    // A: 앞의 점이 사라졌는데도 간 거리에 붙어 있음. B: 휜 곳은 점 사이를 곡선으로 이어 간 거리가 조금 어긋남.
                    const bool good = worst <= (k ? 8.0f : 3.0f) && pixels > 50 && most - least > 60.0f && (k ? path[0] == 0.0f : path[0] > 40.0f);
                    YR_LOG("[effectscroll] %s: %s (max diff %.2f, %u pixels, range %.0f, first path %.0f)\n", good ? "ok" : "FAILED", k ? "strip around bends" : "strip after the tail died",
                           double(worst), pixels, double(most - least), double(path[0]));
                    ok = good && ok;
                }
                return ok;
            }

        private:
            static vec3 centerOf(uint32_t i) { return vec3(70.0f + 120.0f * float(i % 5), i < 5 ? 65.0f : 185.0f, 0); }
            static vec2 sizeOf(uint32_t i) { return i == 6 ? vec2(100, 40) : vec2(80, 80); }
            static vec3 along(uint32_t k, float t) {
                return k ? vec3(330.0f + 280.0f * t, 305.0f + 30.0f * std::sin(t * TAU * 1.5f), 0) : vec3(20.0f + 280.0f * t, 305, 0);
            }

            EffectSurface2D surfaceOf(uint32_t i) const {
                EffectSurface2D s;
                EffectScroll2D& c = s.scroll;
                s.strip = i >= QUADS;
                s.dissolve = i == 8 || i == 9;
                s.dissolveSoftness = 0.0f;
                c.patternCount = i == 2 || i == 3 || i == 4 || i == 8 || i == 9 ? 2 : 1;
                c.patterns[0].texture = &textures[i == 7 ? 3 : 1];
                c.patterns[0].tile = vec2(56, 40);
                c.patterns[1].texture = &textures[2];
                c.patterns[1].tile = vec2(90, 70);
                if (i && i != 7) {
                    c.patterns[0].speed = vec2(50, -30);
                    c.patterns[1].speed = vec2(-20, 65);
                }
                if (i == 7) { c.distort = DISTORT; }
                if (i == 3 || i == 4 || i == 8 || i == 9) {
                    const vec4 COLORS[3] = { vec4(0.1f, 0, 0.6f, 0.6f), vec4(0.2f, 0.8f, 1, 0.9f), vec4(1, 1, 0.6f, 1) };
                    const float STOPS[3] = { 0.05f, 0.25f, 0.6f };
                    for (uint32_t k = 0; k < 3; ++k) {
                        c.colors[k] = COLORS[k];
                        c.stops[k] = STOPS[k];
                    }
                    c.colorCount = 3;
                }
                return s;
            }

            bool start(uint32_t i) {
                if (!materials[i].setTexture(i < QUADS ? &textures[0] : nullptr) || !materials[i].create(pipe, surfaceOf(i))) { return false; }
                items[i].setMaterial(&materials[i]);
                players[i].setEffect(&effects[i]);
                if (!players[i].play(i + 1)) { return false; }
                players[i].update(0);
                return true;
            }

            void put(uint32_t t, uint32_t i, float r, float g, float b, float a) {
                const float v[4] = { r, g, b, a };
                for (int k = 0; k < 4; ++k) { texels[t][i * 4 + k] = uint8_t(clamp(v[k], 0.0f, 1.0f) * 255.0f + 0.5f); }
            }
            /// 선형 읽기(0~1).
            vec4 read(uint32_t t, float u, float v, bool repeat) const {
                const float x = u * float(TEX) - 0.5f, y = v * float(TEX) - 0.5f;
                const int x0 = int(std::floor(x)), y0 = int(std::floor(y)), last = int(TEX) - 1;
                const float fx = x - float(x0), fy = y - float(y0);
                vec4 r(0, 0, 0, 0);
                for (int k = 0; k < 4; ++k) {
                    int tx = x0 + (k & 1), ty = y0 + (k >> 1);
                    if (repeat) { tx &= last; ty &= last; }
                    else { tx = clamp(tx, 0, last); ty = clamp(ty, 0, last); }
                    const float w = (k & 1 ? fx : 1.0f - fx) * (k >> 1 ? fy : 1.0f - fy);
                    for (int c = 0; c < 4; ++c) { r[c] += float(texels[t][(ty * int(TEX) + tx) * 4 + c]) / 255.0f * w; }
                }
                return r;
            }
            /// i 번째 것의 색(일그러뜨리기·녹음은 빼고): 마스크의 uv, 무늬를 붙이는 자리(px), 흐른 만큼 → 바탕에 올린 값(0~255).
            void shade(uint32_t i, const vec2& uv, const vec2& at, const vec4& offset, float* out) const {
                const EffectSurface2D s = surfaceOf(i);
                const EffectScroll2D& c = s.scroll;
                const vec4 mask = i < QUADS ? read(0, uv.x, uv.y, false) : vec4(1, 1, 1, 1);
                vec4 p = read(i == 7 ? 3 : 1, at.x / c.patterns[0].tile.x - offset.x, at.y / c.patterns[0].tile.y - offset.y, true);
                if (c.patternCount > 1) {
                    const vec4 q = read(2, at.x / c.patterns[1].tile.x - offset.z, at.y / c.patterns[1].tile.y - offset.w, true);
                    for (int k = 0; k < 4; ++k) { p[k] *= q[k]; }
                }
                if (c.colorCount) {
                    const float b = (0.299f * p.x + 0.587f * p.y + 0.114f * p.z) * p.w * mask.w;
                    uint32_t k = 0;
                    while (k + 2 < c.colorCount && b > c.stops[k + 1]) { ++k; }
                    const float t = clamp((b - c.stops[k]) / (c.stops[k + 1] - c.stops[k]), 0.0f, 1.0f);
                    for (int n = 0; n < 4; ++n) { p[n] = c.colors[k][n] + (c.colors[k + 1][n] - c.colors[k][n]) * t; }
                }
                const float alpha = mask.w * p.w;
                for (int k = 0; k < 3; ++k) { out[k] = mask[k] * p[k] * alpha * 255.0f + BACK[k] * (1.0f - alpha); }
            }

            static bool report(const char* what) {
                YR_LOG("[effectscroll] %s (result %u)\n", what, unsigned(Graphics::lastResult()));
                return false;
            }

            uint8_t texels[4][TEX * TEX * 4];
            SpritePipeline pipe;
            Scene2D<> scene;
            View2D view;
            Texture textures[4];
            SpriteSheet sheet;
            Effect effects[ALL];
            EffectPlayer players[ALL];
            EffectMaterial2D materials[ALL];
            EffectBatch2D quads[QUADS];
            EffectStripBatch2D strips[STRIPS];
            RenderItem2D<> items[ALL];
        };
    }

    GpuTestBlock* createEffectScrollBlock() { return new EffectScrollBlock(); }
}
#endif // YR_EFFECT
