// effect2d 블록(spec-68 FX1b): 재생기의 파티클을 EffectBatch2D·EffectMaterial2D 로 그립니다.
// 장면(지움 (32, 64, 96, 255)/255, 텍스처 8×8 반투명 격자, NEAREST, 640×360 에서만 검사):
//   y 40   더하기 정도 0·0.2·0.6·1(파티클 값), 이어서 미리 곱한 알파 텍스처(정도 0)와 머티리얼 색.
//   y 110  컷: 2×2 시트의 컷 번호 0·1.6(→ 1)·2(좌우 뒤집힌 컷)·9(→ 끝 컷 3), 첫 컷을 1 로 옮긴 것.
//   y 180  늘이기 0.2 초: 속도 (100, 30°)·(150, −100°)·0(회전 0.4 그대로).
//   y 280  서로 겹친 파티클 24 개: 태어난 순, 뒤→앞(z 무작위), LOCAL 이미터를 옮기고 돌린 것(기준점 (0.2, 0.7), 뒤→앞).
// 검사: 모든 픽셀을 CPU 기준과 비교(겹친 것은 겹마다 8비트로 반올림). 앞의 셋은 여기 적은 수에서, 마지막 줄은 재생기의 열에서 셉니다
//   (순서·자세 곱하기는 여기서 따로 셈). 사각형·텍셀 경계 0.02 안의 픽셀은 뺍니다.
// YR_EFFECT2D_SHOW=flame 이면 검사 없이 불꽃 견본을 그립니다(프레임마다 1/60 초): 왼쪽은 제자리, 오른쪽은 좌우로 움직임, 3배 확대.
//   flame_soft 는 알파·더하기 정도를 낮춰 겹친 가운데가 하얗게 차지 않는 판입니다.
#if defined(YR_EFFECT)   // YERM_EFFECT 를 끄면 블록이 없음
#include "yr_gputest.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/effect/yr_effect.h"
#include "../../src/effect/yr_effect_draw2d.h"
#include "../../src/scene/yr_sprite.h"
#include "../../src/scene/yr_sprite_sheet.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t TEX = 8;
        constexpr uint64_t MS = 1000000ull;
        constexpr float RADIAN = 3.14159265358979f / 180.0f;
        const float CLEAR[3] = { 32.0f / 255.0f, 64.0f / 255.0f, 96.0f / 255.0f };
        const vec4 TINT(1.0f, 0.8f, 0.6f, 0.8f);   // 파티클 색(8비트로 정확히 나타남)
        const vec4 MATERIAL_COLOR(0.5f, 1.0f, 0.75f, 0.5f);

        void texel(uint32_t x, uint32_t y, uint8_t out[4]) {
            out[0] = uint8_t(((x * 7 + y * 3) % 18) * 15);
            out[1] = uint8_t(((x * 5 + y * 11) % 18) * 15);
            out[2] = uint8_t(((x * 13 + y * 2) % 18) * 15);
            out[3] = uint8_t(((x + y * 3) % 5 + 1) * 51);
        }

        class Effect2DBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 1;
            static constexpr uint32_t CASES = 5 + 5 + 3 + 3;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                const bool dark = flame();
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = dark ? 0.03f + 0.01f * float(i) : CLEAR[i]; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~Effect2DBlock() override {
                if (target) { view.removeTarget(target); }
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { YR_LOG("[effect2d] pipeline\n"); return false; }
                const bool ok = flame() ? setupFlame() : setupCases();
                if (!ok || !view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { YR_LOG("[effect2d] setup\n"); return false; }
                return true;
            }

            void update(uint32_t frame) override {
                if (!flame()) { return; }
                const float t = float(frame) / 60.0f;
                players[1].setPosition(vec3(150.0f + 40.0f * std::sin(t * 2.6f), 92, 0));
                for (uint32_t i = 0; i < 2; ++i) {
                    players[i].update(1000000000ull / 60);
                    if (!batches[i].update(players[i], 0)) { failed = true; return; }
                    batches[i].apply(&items[i]);
                }
            }

            bool passed() const override { return !failed; }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.result != GfxResult::OK || img.format != TextureFormat::RGBA8_UNORM) { YR_LOG("[effect2d] f%u readback %u\n", frame, unsigned(img.result)); return false; }
                if (flame()) { return true; }
                if (img.width != 640 || img.height != 360) { YR_LOG("[effect2d] 640x360 only\n"); return false; }
                const uint8_t* px = static_cast<const uint8_t*>(img.data);
                uint32_t fails = 0, checked = 0, skipped = 0;
                int worst = 0;
                for (uint32_t y = 0; y < 360; ++y) {
                    for (uint32_t x = 0; x < 640; ++x) {
                        float c[3] = { CLEAR[0] * 255.0f, CLEAR[1] * 255.0f, CLEAR[2] * 255.0f };
                        bool skip = false;
                        uint32_t covered = 0;
                        for (const Quad& q : quads) {
                            const float dx = float(x) + 0.5f - q.at.x, dy = float(y) + 0.5f - q.at.y;
                            const float cs = std::cos(q.angle), sn = std::sin(q.angle);
                            const float lx = cs * dx + sn * dy + q.pivot.x * q.size.x, ly = -sn * dx + cs * dy + q.pivot.y * q.size.y;
                            const float edge = yr::min(yr::min(lx, q.size.x - lx), yr::min(ly, q.size.y - ly));
                            if (edge < -0.02f) { continue; }
                            if (edge < 0.02f) { skip = true; break; }
                            const float u = (q.cell.x + (q.cell.z - q.cell.x) * lx / q.size.x), v = (q.cell.y + (q.cell.w - q.cell.y) * ly / q.size.y);
                            // 텍셀 경계까지의 거리를 화면 픽셀로 잽니다.
                            if (std::fabs(u - std::round(u)) * q.size.x / std::fabs(q.cell.z - q.cell.x) < 0.02f ||
                                std::fabs(v - std::round(v)) * q.size.y / std::fabs(q.cell.w - q.cell.y) < 0.02f) { skip = true; break; }
                            uint8_t t[4];
                            texel(uint32_t(u), uint32_t(v), t);
                            const float a = float(t[3]) / 255.0f * q.tint.w;
                            for (int k = 0; k < 3; ++k) {
                                const float s = float(t[k]) * a * (&q.tint.x)[k];
                                c[k] = std::floor(yr::min(s + c[k] * (1.0f - a * (1.0f - q.additive)), 255.0f) + 0.5f);
                            }
                            ++covered;
                        }
                        if (skip) { ++skipped; continue; }
                        ++checked;
                        const uint8_t* p = px + size_t(y) * img.rowBytes + size_t(x) * 4;
                        // 겹마다의 반올림은 백엔드가 달리할 수 있어 겹 수만큼 봐줍니다.
                        const int allow = TOLERANCE * yr::max(int(covered), 1);
                        for (int k = 0; k < 3; ++k) {
                            const int diff = std::abs(int(p[k]) - int(std::lround(c[k])));
                            worst = yr::max(worst, diff);
                            if (diff > allow && ++fails <= 8) { YR_LOG("[effect2d] f%u (%u,%u) c%d got %u want %.0f layers %u\n", frame, x, y, k, p[k], c[k], covered); }
                        }
                    }
                }
                YR_LOG("[effect2d] f%u quads %u checked %u skipped %u max diff %d failed %u\n", frame, uint32_t(quads.size()), checked, skipped, worst, fails);
                return fails == 0 && skipped < 4000 && quads.size() == CASES - 3 + 3 * CROWD;
            }

        private:
            static constexpr uint32_t CROWD = 24;

            /// CPU 기준의 사각형 하나(그린 순서로). cell 은 텍셀 좌표의 (왼쪽, 위, 오른쪽, 아래).
            struct Quad {
                vec2 at, size, pivot{ 0.5f, 0.5f };
                float angle = 0.0f;
                vec4 cell{ 0, 0, 8, 8 };
                vec4 tint = TINT;
                float additive = 0.0f;
            };

            static bool flame() {
                const char* v = std::getenv("YR_EFFECT2D_SHOW");
                return v && !std::strncmp(v, "flame", 5);
            }

            /// 이펙트 하나를 재생해 놓고 항목으로 더합니다.
            bool show(uint32_t i, const EffectBuilder::Result built, EffectMaterial2D* material, const EffectDraw2D& draw) {
                if (built != EffectBuilder::Result::OK) { YR_LOG("[effect2d] build %u: %u\n", i, unsigned(built)); return false; }
                players[i].setEffect(&effects[i]);
                if (!players[i].play(100 + i)) { return false; }
                players[i].update(100 * MS);
                if (!batches[i].update(players[i], 0, draw)) { YR_LOG("[effect2d] batch %u\n", i); return false; }
                batches[i].apply(&items[i]);
                items[i].setMaterial(material);
                return scene.add(&items[i]);
            }

            /// 시각 0 에 count 개를 뿌리는 이미터.
            static EffectEmitterDesc still(float x, float y, uint32_t count = 1) {
                EffectEmitterDesc d;
                d.maxParticles = count;
                d.center = vec3(x, y, 0);
                d.life = 10.0f;
                d.size = vec4(48, 48, 0, 0);
                d.color = TINT;
                return d;
            }

            bool setupCases() {
                uint8_t straight[TEX * TEX * 4], premultiplied[TEX * TEX * 4];
                for (uint32_t y = 0; y < TEX; ++y) {
                    for (uint32_t x = 0; x < TEX; ++x) {
                        const uint32_t at = (y * TEX + x) * 4;
                        texel(x, y, straight + at);
                        for (int c = 0; c < 3; ++c) { premultiplied[at + c] = uint8_t(uint32_t(straight[at + c]) * straight[at + 3] / 255); }
                        premultiplied[at + 3] = straight[at + 3];
                    }
                }
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = TEX;
                to.height = TEX;
                to.data = straight;
                textures[0] = Graphics::createTexture(to);
                to.data = premultiplied;
                textures[1] = Graphics::createTexture(to);
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if (!textures[0] || !textures[1] || !nearest) { YR_LOG("[effect2d] textures\n"); return false; }
                if (!materials[0].create(pipe) || !materials[0].setTexture(&textures[0], &nearest)) { return false; }
                // 만들기 전에 정한 것이 반영되는지도 봅니다.
                if (!materials[1].setTexture(&textures[1], &nearest, true) || !materials[1].setColor(MATERIAL_COLOR) || !materials[1].create(pipe)) { return false; }
                static const char SHEET[] = R"({"texture":"grid","sprites":{"a":{"rect":[0,0,4,4]},"b":{"rect":[4,0,8,4]},"c":{"rect":[4,4,0,8]},"d":{"rect":[4,4,8,8]}}})";
                uint32_t line = 0;
                if (SpriteSheet::parse(SHEET, sizeof(SHEET) - 1, &sheet, &line) != SpriteSheet::Result::OK ||
                    sheet.attachTexture(&textures[0], TEX, TEX) != SpriteSheet::Result::OK) { YR_LOG("[effect2d] sheet\n"); return false; }

                uint32_t n = 0;
                // 1. 더하기 정도와 미리 곱한 알파.
                const float ADDITIVE[5] = { 0.0f, 51.0f / 255.0f, 153.0f / 255.0f, 1.0f, 0.0f };
                for (uint32_t i = 0; i < 5; ++i, ++n) {
                    EffectBuilder b;
                    EffectEmitterDesc d = still(60.0f + 80.0f * float(i), 40);
                    d.additive = ADDITIVE[i];
                    b.burst(b.emitter(d), 0, 1);
                    const EffectBuilder::Result r = b.build(&effects[n]);
                    if (!show(n, r, &materials[i == 4 ? 1 : 0], EffectDraw2D())) { return false; }
                    Quad q;
                    q.at = vec2(d.center.x, d.center.y);
                    q.size = vec2(48, 48);
                    q.additive = ADDITIVE[i];
                    if (i == 4) { q.tint = TINT * MATERIAL_COLOR; }
                    quads.pushBack(q);
                }
                // 2. 컷.
                const float FRAME[5] = { 0.0f, 1.6f, 2.0f, 9.0f, 0.0f };
                const vec4 CELL[5] = { vec4(0, 0, 4, 4), vec4(4, 0, 8, 4), vec4(4, 4, 0, 8), vec4(4, 4, 8, 8), vec4(4, 0, 8, 4) };
                for (uint32_t i = 0; i < 5; ++i, ++n) {
                    EffectBuilder b;
                    const EffectEmitterDesc d = still(60.0f + 80.0f * float(i), 110);
                    const uint32_t e = b.emitter(d);
                    b.burst(e, 0, 1);
                    b.frameOverLife(e, FRAME[i]);
                    const EffectBuilder::Result r = b.build(&effects[n]);
                    EffectDraw2D draw;
                    draw.sheet = &sheet;
                    draw.firstSprite = i == 4 ? 1 : 0;
                    draw.spriteCount = i == 4 ? 2 : 4;
                    if (!show(n, r, &materials[0], draw)) { return false; }
                    Quad q;
                    q.at = vec2(d.center.x, d.center.y);
                    q.size = vec2(48, 48);
                    q.cell = CELL[i];
                    quads.pushBack(q);
                }
                // 3. 늘이기: 0.1 초 뒤의 자리 = 처음 + 속도 × 0.1, 너비 = 24 + 속력 × 0.2.
                const float SPEED[3] = { 100, 150, 0 }, DIRECTION[3] = { 30 * RADIAN, -100 * RADIAN, 0 };
                for (uint32_t i = 0; i < 3; ++i, ++n) {
                    EffectBuilder b;
                    EffectEmitterDesc d = still(80.0f + 120.0f * float(i), 185);
                    d.size = vec4(24, 12, 0, 0);
                    d.speed = SPEED[i];
                    d.direction = DIRECTION[i];
                    d.rotation = 0.4f;
                    b.burst(b.emitter(d), 0, 1);
                    const EffectBuilder::Result r = b.build(&effects[n]);
                    EffectDraw2D draw;
                    draw.stretch = 0.2f;
                    if (!show(n, r, &materials[0], draw)) { return false; }
                    Quad q;
                    q.at = vec2(d.center.x + std::cos(DIRECTION[i]) * SPEED[i] * 0.1f, d.center.y + std::sin(DIRECTION[i]) * SPEED[i] * 0.1f);
                    q.size = vec2(24 + SPEED[i] * 0.2f, 12);
                    q.angle = SPEED[i] > 0 ? DIRECTION[i] : 0.4f;
                    quads.pushBack(q);
                }
                // 4. 겹친 묶음: 태어난 순, 뒤→앞, LOCAL + 자세.
                for (uint32_t i = 0; i < 3; ++i, ++n) {
                    EffectBuilder b;
                    EffectEmitterDesc d = still(i == 2 ? 0.0f : 100.0f + 180.0f * float(i), i == 2 ? 0.0f : 285.0f, CROWD);
                    d.flat = false;
                    d.shape = EffectShape::BOX;
                    d.half = vec3(50, 25, 10);
                    d.size = EffectValue::range(vec4(20, 30, 0, 0), vec4(50, 40, 0, 0));
                    d.rotation = EffectValue::range(-3.0f, 3.0f);
                    d.color = EffectValue::range(vec4(0.2f, 1, 0.4f, 0.7f), vec4(1, 0.2f, 1, 1));
                    d.additive = EffectValue::range(0.0f, 0.5f);
                    d.space = i == 2 ? EffectSpace::LOCAL : EffectSpace::WORLD;
                    b.burst(b.emitter(d), 0, CROWD);
                    const EffectBuilder::Result r = b.build(&effects[n]);
                    EffectDraw2D draw;
                    draw.sort = i == 0 ? EffectSort::BIRTH : EffectSort::BACK_TO_FRONT;
                    if (i == 2) {
                        draw.pivot = vec2(0.2f, 0.7f);
                        players[n].setPosition(vec3(480, 270, 0));
                        players[n].setAngle(0.5f);
                    }
                    if (!show(n, r, &materials[0], draw)) { return false; }
                    crowd(players[n].particles(0), draw, i == 2 ? vec2(480, 270) : vec2(0, 0), i == 2 ? 0.5f : 0.0f);
                }
                return n == CASES;
            }

            /// 재생기의 열에서 기준 사각형을 그린 순서로 더합니다.
            void crowd(const EffectParticles& p, const EffectDraw2D& draw, const vec2& origin, float angle) {
                Array<uint32_t> order;
                for (uint32_t i = 0; i < p.count(); ++i) {   // 끼워 넣기 정렬(같은 z 는 태어난 순)
                    uint32_t at = i;
                    const float* z = p.column(EffectColumn::POSITION_Z);
                    order.pushBack(i);
                    while (draw.sort == EffectSort::BACK_TO_FRONT && at > 0 && z[order[at - 1]] > z[i]) { order[at] = order[at - 1]; --at; }
                    order[at] = i;
                }
                const float cs = std::cos(angle), sn = std::sin(angle);
                for (uint32_t i : order) {
                    const float x = p.column(EffectColumn::POSITION_X)[i], y = p.column(EffectColumn::POSITION_Y)[i];
                    Quad q;
                    q.at = vec2(origin.x + cs * x - sn * y, origin.y + sn * x + cs * y);
                    q.size = vec2(p.column(EffectColumn::SIZE_X)[i], p.column(EffectColumn::SIZE_Y)[i]);
                    q.pivot = draw.pivot;
                    q.angle = p.column(EffectColumn::ROTATION)[i] + angle;
                    const EffectColumn COLOR[4] = { EffectColumn::COLOR_R, EffectColumn::COLOR_G, EffectColumn::COLOR_B, EffectColumn::COLOR_A };
                    for (int k = 0; k < 4; ++k) { (&q.tint.x)[k] = std::floor(p.column(COLOR[k])[i] * 255.0f + 0.5f) / 255.0f; }
                    q.additive = std::floor(p.column(EffectColumn::ADDITIVE)[i] * 255.0f + 0.5f) / 255.0f;
                    quads.pushBack(q);
                }
            }

            bool setupFlame() {
                constexpr uint32_t DOT = 64;
                const bool soft = !std::strcmp(std::getenv("YR_EFFECT2D_SHOW"), "flame_soft");
                static uint8_t dot[DOT * DOT * 4];
                for (uint32_t y = 0; y < DOT; ++y) {
                    for (uint32_t x = 0; x < DOT; ++x) {   // 가운데가 1 이고 가장자리에서 기울기까지 0 인 둥근 점
                        const float dx = (float(x) + 0.5f) / (DOT * 0.5f) - 1.0f, dy = (float(y) + 0.5f) / (DOT * 0.5f) - 1.0f;
                        const float k = yr::max(1.0f - dx * dx - dy * dy, 0.0f);
                        uint8_t* p = dot + (y * DOT + x) * 4;
                        p[0] = p[1] = p[2] = 255;
                        p[3] = uint8_t(k * k * 255.0f + 0.5f);
                    }
                }
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = DOT;
                to.height = DOT;
                to.data = dot;
                textures[0] = Graphics::createTexture(to);
                if (!textures[0] || !materials[0].create(pipe) || !materials[0].setTexture(&textures[0])) { return false; }

                EffectBuilder b;
                EffectEmitterDesc d;
                d.maxParticles = 64;
                d.loop = true;
                d.rate = 60;
                d.shape = EffectShape::CIRCLE;
                d.radius = soft ? 7.0f : 10.0f;
                d.life = EffectValue::range(0.5f, 0.9f);
                d.direction = EffectValue::range(-100 * RADIAN, -80 * RADIAN);
                d.speed = soft ? EffectValue::range(70, 130) : EffectValue::range(60, 110);
                d.size = soft ? EffectValue::range(22, 36) : EffectValue::range(28, 44);
                d.rotation = EffectValue::range(0, 360 * RADIAN);
                d.additive = soft ? 0.6f : 1.0f;
                const uint32_t e = b.emitter(d);
                b.drag(e, 1.2f);
                b.noiseWind(e, vec3(40, 40, 0), 64);
                const EffectKey size[] = { { 0.0f, 0.4f }, { 0.2f, 1.0f }, { 1.0f, 0.0f } };
                b.sizeOverLife(e, EffectValue::curve(size, 3));
                const EffectKey color[] = { { 0.0f, vec4(1, 0.9f, 0.5f, 1) }, { 0.5f, vec4(1, 0.4f, 0.1f, 0.8f) }, { 1.0f, vec4(0.4f, 0.1f, 0.1f, 0) } };
                const EffectKey softColor[] = { { 0.0f, vec4(1, 0.75f, 0.3f, 0.5f) }, { 0.4f, vec4(1, 0.35f, 0.06f, 0.5f) }, { 1.0f, vec4(0.5f, 0.08f, 0.04f, 0) } };
                b.colorOverLife(e, EffectValue::curve(soft ? softColor : color, 3));
                if (b.build(&effects[0]) != EffectBuilder::Result::OK) { return false; }
                camera.setLocalUniformScale(1.0f / 3.0f);
                view.camera.attachTo(&camera);
                bool ok = true;
                for (uint32_t i = 0; i < 2; ++i) {
                    players[i].setEffect(&effects[0]);
                    players[i].setPosition(vec3(i ? 150.0f : 50.0f, 92, 0));
                    items[i].setMaterial(&materials[0]);
                    ok = ok && players[i].play(7 + i) && batches[i].update(players[i], 0);   // 아직 파티클 없음
                    batches[i].apply(&items[i]);
                    ok = ok && scene.add(&items[i]);
                }
                return ok;
            }

            PassGraph* target = nullptr;
            SpritePipeline pipe;
            Texture textures[2];   // 곱하지 않은 알파(불꽃은 둥근 점), 미리 곱한 알파
            Sampler nearest;
            SpriteSheet sheet;
            EffectMaterial2D materials[2];
            Effect effects[CASES];
            EffectPlayer players[CASES];
            EffectBatch2D batches[CASES];
            RenderItem2D<> items[CASES];
            Transform2D<> camera;
            Scene2D<> scene;
            View2D view;
            Array<Quad> quads;
            bool failed = false;
        };
    }

    GpuTestBlock* createEffect2DBlock() { return new Effect2DBlock(); }
}
#endif // YR_EFFECT
