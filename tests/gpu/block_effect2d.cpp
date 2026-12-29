// effect2d 블록(spec-68 FX1b): 재생기의 파티클을 EffectBatch2D·EffectMaterial2D 로 그립니다.
// 장면(지움 (32, 64, 96, 255)/255, 텍스처 8×8 반투명 격자, NEAREST, 640×360 에서만 검사):
//   y 40   더하기 정도 0·0.2·0.6·1(파티클 값), 이어서 미리 곱한 알파 텍스처(정도 0)와 머티리얼 색.
//   y 110  컷: 2×2 시트의 컷 번호 0·1.6(→ 1)·2(좌우 뒤집힌 컷)·9(→ 끝 컷 3), 첫 컷을 1 로 옮긴 것.
//   y 180  늘이기 0.2 초: 속도 (100, 30°)·(150, −100°)·0(회전 0.4 그대로).
//   y 280  서로 겹친 파티클 24 개: 태어난 순, 뒤→앞(z 무작위), LOCAL 이미터를 옮기고 돌린 것(기준점 (0.2, 0.7), 뒤→앞).
//   오른쪽 위(FX1c)  코드로 놓은 이펙트(x 440~540)와 장 부품 Effect2D 로 놓은 것(x 540~640)이 같은 그림인지(8비트 4 까지 — 100 px 떨어져
//          float 반올림이 다르고, 그 차가 겹친 층마다 쌓임). 위 줄은 시트·색·정렬·가위·회전, 아래 줄은 재생 중에 애셋을 다시 읽어 새 정의로 바뀐 것. 화면 밖에서
//          멈춤·이어 감과 신호도 여기서 봅니다.
// 검사: 모든 픽셀을 CPU 기준과 비교(겹친 것은 겹마다 8비트로 반올림). 앞의 셋은 여기 적은 수에서, 마지막 줄은 재생기의 열에서 셉니다
//   (순서·자세 곱하기는 여기서 따로 셈). 사각형·텍셀 경계 0.02 안의 픽셀은 뺍니다.
// YR_EFFECT2D_SHOW=flame 이면 검사 없이 불꽃 견본을 그립니다(프레임마다 1/60 초): 왼쪽은 제자리, 오른쪽은 좌우로 움직임, 3배 확대.
//   이펙트는 samples/effects/assets/flame.yreffect 이고 장 부품으로 놓습니다.
// YR_EFFECT2D_SHOW=flow 이면 검사 없이 흐름·녹음 견본을 그립니다(FX1d): 왼쪽부터 뚝뚝 끊기는 연기(같은 컷, 흐름 없음), 흐름 플립북 연기,
//   흐름 지도 기운, 타서 사라지는 카드.
// YR_EFFECT2D_SHOW=surface 이면 흐름·녹음의 셰이더 판을 봅니다(suite 의 effect2d_surface): 파티클 하나씩을 놓고 여기 적은 식(선형 표본까지
//   CPU 로 셈)과 모든 픽셀을 비교합니다. 선형 표본의 정밀도(하드웨어는 8 비트 비율)와 컷 비율의 8 비트 반올림 때문에 4 까지 봐줍니다.
//   내장 잡음을 쓰는 넷은 성질만 봅니다: 정도 0 은 녹음 없는 그림과 같음, 1 은 바탕 그대로, 0.5 는 넓이의 절반쯤, 흐름은 그림이 달라짐.
// YR_EFFECT2D_SHOW=afterimage 이면 2D 잔상을 봅니다(FX1e, suite 의 effect2d_afterimage). 모든 픽셀을 CPU 기준과 비교:
//   y 60   시트 둘(텍스처 둘)을 번갈아 찍으며 지나간 겹친 잔상 — 겹치는 순서가 찍은 순서. 둘째 텍스처의 핸들은 찍은 뒤 놓습니다.
//   y 160  한 색 실루엣(더하기 0.4, 나이 따라 커지고 옅어짐), 역시 시트 둘.
//   y 290  컷 애니 렌더러에서 바로 찍은 것(뒤집힘·회전·배율): 왼쪽 렌더러 자신의 그림과 320 px 오른쪽의 잔상이 같은지.
// YR_EFFECT2D_SHOW=gallery 이면 검사 없이 맞은 자국·폭발·달리기 잔상 견본을 그립니다.
#if defined(YR_EFFECT)   // YERM_EFFECT 를 끄면 블록이 없음
#include "yr_gputest.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_stage.h"
#include "../../src/core/yr_system.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/effect/yr_afterimage2d.h"
#include "../../src/effect/yr_effect.h"
#include "../../src/effect/yr_effect_asset.h"
#include "../../src/effect/yr_effect_draw2d.h"
#include "../../src/effect/yr_stage_effect2d.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_sprite.h"
#include "../../src/scene/yr_sprite_anim.h"
#include "../../src/scene/yr_sprite_sheet.h"
#include "../../src/scene/yr_stage_scene2d.h"
#include "../../src/scene/yr_timeline.h"
#include "effects_pack_yrpack.h"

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

        // 장 부품 쪽(FX1c). BEFORE·AFTER 는 길이가 같아 메모리 팩 안에서 바꿔 쓸 수 있습니다.
        const char* const STAGE = R"({ "stage": 1, "nodes": [
  { "key": "a", "parts": [ { "type": "Transform2D", "position": [590, 50], "rotation": 0.6 },
      { "type": "Effect2D", "effect": "t/a.yreffect", "color": [0.5, 1, 0.75, 0.8], "sortPriority": 4, "scissor": [552, 8, 80, 84], "seed": 21 } ] },
  { "key": "b", "parts": [ { "type": "Transform2D", "position": [590, 150] }, { "type": "Effect2D", "effect": "t/b.yreffect", "seed": 22 } ] },
  { "key": "c", "parts": [ { "type": "Effect2D", "effect": "t/b.yreffect", "autoplay": false } ] }
] })";
        const char* const STAGE_FLAME = R"({ "stage": 1, "nodes": [
  { "key": "left", "parts": [ { "type": "Transform2D", "position": [50, 92] }, { "type": "Effect2D", "effect": "fx/flame.yreffect", "seed": 7 } ] },
  { "key": "right", "parts": [ { "type": "Transform2D", "position": [150, 92] }, { "type": "Effect2D", "effect": "fx/flame.yreffect", "seed": 8 } ] }
] })";
        const char* const EFFECT_A = R"({ "offscreen": "pause", "signals": [ { "name": "boom", "ms": 40 } ], "emitters": [
  { "name": "glow", "space": "local", "spawn": { "bursts": [ { "ms": 0, "count": 3 } ], "shape": { "type": "circle", "radius": 20 } },
    "start": { "size": 40, "color": [1, 0.5, 0.25, 0.5] }, "draw": { "type": "sprite", "sheet": "fx/basic.sheet", "sprite": "soft", "additive": 0.5 } },
  { "name": "chips", "spawn": { "rate": 60 }, "start": { "direction_deg": { "range": [-40, 40] }, "speed": { "range": [40, 200] }, "size": [14, 6], "color": [0.2, 0.8, 1, 0.8] },
    "draw": { "type": "sprite", "priority": -1, "stretch": 0.05 } } ] })";
        const char* const EFFECT_BEFORE = R"({ "emitters": [
  { "name": "dots", "loop": true, "spawn": { "rate": 20, "shape": { "type": "box", "half": [15, 15] } }, "start": { "size": 8.50e0 }, "draw": { "type": "sprite" } } ] })";
        const char* const EFFECT_AFTER = R"({ "emitters": [
  { "name": "dots", "loop": true, "spawn": { "rate": 90, "shape": { "type": "box", "half": [35, 35] } }, "start": { "size": 12.5e0 }, "draw": { "type": "sprite" } } ] })";

        const char* const STAGE_FLOW = R"({ "stage": 1, "nodes": [
  { "key": "cut", "parts": [ { "type": "Transform2D", "position": [80, 180] }, { "type": "Effect2D", "effect": "t/puff_cut.yreffect", "seed": 1 } ] },
  { "key": "puff", "parts": [ { "type": "Transform2D", "position": [240, 180] }, { "type": "Effect2D", "effect": "fx/puff.yreffect", "seed": 1 } ] },
  { "key": "aura", "parts": [ { "type": "Transform2D", "position": [400, 180] }, { "type": "Effect2D", "effect": "fx/aura.yreffect", "seed": 1 } ] },
  { "key": "burn", "parts": [ { "type": "Transform2D", "position": [560, 180] }, { "type": "Effect2D", "effect": "fx/burn.yreffect", "seed": 1 } ] }
] })";
        const char* const STAGE_GALLERY = R"({ "stage": 1, "nodes": [
  { "key": "hit", "parts": [ { "type": "Transform2D", "position": [110, 180] }, { "type": "Effect2D", "effect": "fx/hit.yreffect", "seed": 1 } ] },
  { "key": "explosion", "parts": [ { "type": "Transform2D", "position": [310, 190] }, { "type": "Effect2D", "effect": "fx/explosion.yreffect", "seed": 1 } ] },
  { "key": "runner", "parts": [ { "type": "Transform2D", "position": [530, 200] },
      { "type": "SpriteAnim", "animation": "fx/runner.anim", "clip": "run", "sortPriority": 10 },
      { "type": "Effect2D", "effect": "fx/run.yreffect", "seed": 1 } ] }
] })";
        const char* const EFFECT_PUFF_CUT = R"({ "emitters": [
  { "name": "puff", "duration_ms": 1800, "loop": true, "spawn": { "bursts": [ { "ms": 0, "count": 1 } ] }, "start": { "life_ms": 1700, "size": 150 },
    "modules": [ { "type": "frame_over_life", "frame": { "curve": [[0, 0], [1, 15]] } } ],
    "draw": { "type": "sprite", "sheet": "fx/puff.sheet", "sprite": "00", "frames": 16 } } ] })";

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
                const bool dark = showing("flame") || showing("flow") || showing("gallery");
                for (int i = 0; i < 3; ++i) { po.color[0].clear[i] = dark ? 0.03f + 0.01f * float(i) : CLEAR[i]; }
                po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~Effect2DBlock() override {
                stage.unload();
                if (target) { view.removeTarget(target); }
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { YR_LOG("[effect2d] pipeline\n"); return false; }
                const bool ok = showing("flame") ? setupFlame() : showing("flow") ? placeStage("t/flow.yrstage") : showing("surface") ? setupSurface()
                                                     : showing("gallery") ? placeStage("t/gallery.yrstage") : showing("afterimage") ? setupAfterimage()
                                                     : setupCases() && setupStage();
                if (!ok || !view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { YR_LOG("[effect2d] setup\n"); return false; }
                return true;
            }

            void update(uint32_t frame) override {
                if (showing("flow")) { for (const char* key : { "cut", "puff", "aura", "burn" }) { step(key, 1000000000ull / 60); } }
                if (showing("gallery")) { updateGallery(frame); }
                if (dummy && frame == 3) { dummy.reset(); }   // 앞서 넣은 항목이 빠지며 씬 안의 번호가 바뀜
                if (!showing("flame")) { return; }
                const float t = float(frame) / 60.0f;
                const auto right = stage.find(StageKey("right")).getComponent<StageTransform2D>();
                if (!right) { failed = true; return; }
                right->transform->setLocalPosition(vec2(150.0f + 40.0f * std::sin(t * 2.6f), 92));
                step("left", 1000000000ull / 60);
                step("right", 1000000000ull / 60);
            }

            bool passed() const override { return !failed; }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.result != GfxResult::OK || img.format != TextureFormat::RGBA8_UNORM) { YR_LOG("[effect2d] f%u readback %u\n", frame, unsigned(img.result)); return false; }
                if (showing("flame") || showing("flow") || showing("gallery")) { return true; }
                if (img.width != 640 || img.height != 360) { YR_LOG("[effect2d] 640x360 only\n"); return false; }
                const uint8_t* px = static_cast<const uint8_t*>(img.data);
                if (showing("surface")) { return checkSurface(frame, px, img.rowBytes); }
                if (showing("afterimage")) { return checkQuads(frame, px, img.rowBytes, 640, 640, 220) && checkCapture(frame, px, img.rowBytes); }
                // 장 부품과 코드.
                int apart = 0;
                uint32_t drawn[2] = {};
                for (uint32_t y = 0; y < 192; ++y) {   // 그 아래는 y 280 줄이 넘어옴
                    for (uint32_t x = 440; x < 540; ++x) {
                        const uint8_t* a = px + size_t(y) * img.rowBytes + size_t(x) * 4;
                        const uint8_t* b = a + 400;
                        for (int k = 0; k < 3; ++k) { apart = yr::max(apart, std::abs(int(a[k]) - int(b[k]))); }
                        if (b[0] != 32 || b[1] != 64 || b[2] != 96) { ++drawn[y / 100]; }
                    }
                }
                YR_LOG("[effect2d] f%u stage: max diff %d drawn %u %u\n", frame, apart, drawn[0], drawn[1]);
                const bool stageOk = apart <= 4 && drawn[0] > 500 && drawn[1] > 1500;
                return checkQuads(frame, px, img.rowBytes, 440, 640, 360) && stageOk && quads.size() == CASES - 3 + 3 * CROWD;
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
                /// 둘째 텍스처(첫째의 r·b 를 바꾼 것), 알파만.
                bool other = false, silhouette = false;
            };

            /// quads 와 비교합니다(y 200 위는 x < above, 아래는 x < below, y < height).
            bool checkQuads(uint32_t frame, const uint8_t* px, uint32_t rowBytes, uint32_t above, uint32_t below, uint32_t height) const {
                uint32_t fails = 0, checked = 0, skipped = 0;
                int worst = 0;
                for (uint32_t y = 0; y < height; ++y) {
                    for (uint32_t x = 0; x < (y < 200 ? above : below); ++x) {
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
                            if (q.other) {
                                const uint8_t r = t[0];
                                t[0] = t[2];
                                t[2] = r;
                            }
                            if (q.silhouette) { t[0] = t[1] = t[2] = 255; }
                            const float a = float(t[3]) / 255.0f * q.tint.w;
                            for (int k = 0; k < 3; ++k) {
                                const float s = float(t[k]) * a * (&q.tint.x)[k];
                                c[k] = std::floor(yr::min(s + c[k] * (1.0f - a * (1.0f - q.additive)), 255.0f) + 0.5f);
                            }
                            ++covered;
                        }
                        if (skip) { ++skipped; continue; }
                        ++checked;
                        const uint8_t* p = px + size_t(y) * rowBytes + size_t(x) * 4;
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
                return fails == 0 && skipped < 4000;
            }

            static bool showing(const char* what) {
                const char* v = std::getenv("YR_EFFECT2D_SHOW");
                return v && !std::strcmp(v, what);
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

            // ── 잔상(FX1e) ─────────────────────────────────────────────────────────
            static constexpr uint32_t SHOTS = 14;

            /// f 번째 프레임의 모습: 텍스처 둘을 번갈아(가끔 이어서), 컷·각·색을 바꿔 가며.
            static Quad shot(uint32_t f) {
                const vec4 CELL[4] = { vec4(0, 0, 4, 4), vec4(4, 0, 8, 4), vec4(4, 4, 0, 8), vec4(4, 4, 8, 8) };
                Quad q;
                q.other = f % 5 == 1 || f % 5 == 3;
                q.cell = CELL[f % 4];
                q.size = vec2(56, 40.0f + 8.0f * float(f % 3));
                q.pivot = vec2(0.5f, 0.75f);
                q.angle = 0.1f * float(f % 7) - 0.3f;
                q.tint = vec4(1.0f, 204.0f / 255.0f, f % 2 ? 0.2f : 0.6f, 0.8f);
                return q;
            }

            bool setupAfterimage() {
                uint8_t first[TEX * TEX * 4], second[TEX * TEX * 4];
                for (uint32_t i = 0; i < TEX * TEX; ++i) {
                    texel(i % TEX, i / TEX, first + i * 4);
                    const uint8_t* t = first + i * 4;
                    const uint8_t swapped[4] = { t[2], t[1], t[0], t[3] };
                    std::memcpy(second + i * 4, swapped, 4);
                }
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = to.height = TEX;
                to.data = first;
                textures[0] = Graphics::createTexture(to);
                to.data = second;
                textures[1] = Graphics::createTexture(to);
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if (!textures[0] || !textures[1] || !nearest) { YR_LOG("[effect2d] textures\n"); return false; }
                // 먼저 넣고 나중에 빼는 항목(씬이 마지막 것을 그 자리로 옮김).
                dummy = makeUnique<RenderItem2D<>>();
                dummy->setLocalAABB(AABB2D(vec2(0, 0), vec2(1, 1)));
                if (!scene.add(dummy.get())) { return false; }

                for (uint32_t row = 0; row < 2; ++row) {
                    EffectBuilder b;
                    EffectEmitterDesc d;
                    d.maxParticles = 32;
                    d.loop = true;
                    d.rate = 50.0f;   // 20 ms 마다 하나
                    d.life = 1.0f;
                    d.size = 1.0f;
                    d.additive = row ? 102.0f / 255.0f : 0.0f;
                    if (row) { d.color = vec4(0.2f, 0.6f, 1.0f, 1.0f); }
                    const uint32_t e = b.emitter(d);
                    const EffectKey grow[2] = { { 0.0f, vec4(0.5f, 0.5f, 0, 0) }, { 1.0f, vec4(2.0f, 2.0f, 0, 0) } };
                    const EffectKey fade[2] = { { 0.0f, vec4(1, 1, 1, 1) }, { 1.0f, vec4(1, 1, 1, 0) } };
                    if (row) {
                        b.sizeOverLife(e, EffectValue::curve(grow, 2));
                        b.colorOverLife(e, EffectValue::curve(fade, 2));
                    }
                    if (b.build(&effects[row]) != EffectBuilder::Result::OK) { YR_LOG("[effect2d] afterimage build\n"); return false; }
                    AfterimageDraw2D draw;
                    draw.surface.silhouette = row == 1;
                    draw.sortPriority = int16_t(row);
                    EffectPlayer& p = players[row];
                    p.setEffect(&effects[row]);
                    if (!afterimages[row].create(pipe, scene, draw) || !p.play(1)) { return false; }
                    // 한 프레임 20 ms: 프레임마다 하나씩 태어남.
                    Array<uint32_t> shots;
                    for (uint32_t f = 0; f < SHOTS; ++f) {
                        const vec2 at(70.0f + 34.0f * float(f), row ? 165.0f : 70.0f);
                        if (f == 0) { p.warp(vec3(at.x, at.y, 0)); }
                        p.setPosition(vec3(at.x, at.y, 0));
                        p.setAngle(row ? 0.7f : 0.0f);   // 재생기의 각은 그림에 겹쳐 들지 않음
                        p.update(20 * MS);
                        while (shots.size() < p.emitted(0)) { shots.pushBack(f); }
                        const Quad q = shot(f);
                        AfterimageLook2D look;
                        look.texture = textures[q.other ? 1 : 0];
                        look.sampler = nearest;
                        look.sprite.position = vec2(1000, 1000);   // 보지 않음
                        look.sprite.size = q.size;
                        look.sprite.pivot = q.pivot;
                        look.sprite.angle = q.angle;
                        look.sprite.uv = vec4(q.cell.x, q.cell.y, q.cell.z, q.cell.w) * (1.0f / float(TEX));
                        for (uint32_t k = 0; k < 4; ++k) { reinterpret_cast<uint8_t*>(&look.sprite.color)[k] = uint8_t((&q.tint.x)[k] * 255.0f + 0.5f); }
                        if (!afterimages[row].setLook(look) || !afterimages[row].update(p, 0)) { YR_LOG("[effect2d] afterimage %u %u\n", row, f); return false; }
                    }
                    // 기준: 자리·배율·색은 재생기의 열, 모습은 태어난 프레임의 것.
                    const EffectParticles& q = p.particles(0);
                    if (q.count() < SHOTS - 1 || shots.size() < q.count() || q.ordinal()[0] != 0) { YR_LOG("[effect2d] afterimage count %u\n", q.count()); return false; }
                    uint32_t changes = 1;
                    for (uint32_t i = 0; i < q.count(); ++i) {
                        Quad one = shot(shots[i]);
                        if (i && one.other != shot(shots[i - 1]).other) { ++changes; }
                        one.at = vec2(q.column(EffectColumn::POSITION_X)[i], q.column(EffectColumn::POSITION_Y)[i]);
                        one.size = one.size * q.column(EffectColumn::SIZE_X)[i];
                        const vec4 c(q.column(EffectColumn::COLOR_R)[i], q.column(EffectColumn::COLOR_G)[i], q.column(EffectColumn::COLOR_B)[i], q.column(EffectColumn::COLOR_A)[i]);
                        one.tint = row ? vec4(c.x, c.y, c.z, c.w * one.tint.w) : c * one.tint;
                        for (uint32_t k = 0; k < 4; ++k) { (&one.tint.x)[k] = std::floor((&one.tint.x)[k] * 255.0f + 0.5f) / 255.0f; }
                        one.additive = row ? 102.0f / 255.0f : 0.0f;
                        one.silhouette = row == 1;
                        quads.pushBack(one);
                    }
                    YR_LOG("[effect2d] afterimage row %u: %u shots, %u draws\n", row, afterimages[row].count(), afterimages[row].drawCount());
                    if (afterimages[row].count() != q.count() || afterimages[row].drawCount() != changes || changes < 5) { return false; }
                }

                // 파티클이 다 죽은 묶음은 아무것도 그리지 않음(메시에 남은 옛 인스턴스가 나오면 오른쪽 위에서 checkQuads 가 잡음).
                {
                    EffectBuilder b;
                    EffectEmitterDesc d = still(600, 110, 4);
                    d.life = 0.05f;
                    b.burst(b.emitter(d), 0, 4);
                    if (b.build(&effects[4]) != EffectBuilder::Result::OK || !materials[0].create(pipe)) { return false; }
                    players[4].setEffect(&effects[4]);
                    players[4].play(1);
                    items[4].setMaterial(&materials[0]);
                    for (uint32_t k = 0; k < 2; ++k) {
                        players[4].update(k ? 100 * MS : MS);
                        if (!batches[4].update(players[4], 0) || batches[4].count() != (k ? 0u : 4u)) { YR_LOG("[effect2d] emptied batch %u\n", k); return false; }
                        batches[4].apply(&items[4]);
                    }
                    if (!scene.add(&items[4])) { return false; }
                }

                // 렌더러에서 바로 찍기: 왼쪽은 렌더러 자신, 오른쪽 320 px 에 잔상.
                static const char SHEET[] = R"({"texture":"grid","sprites":{"a":{"rect":[0,0,4,8],"origin":[1,6]},"b":{"rect":[4,0,8,8],"origin":[2,4]}}})";
                static const char ANIM[] = R"({"sheet":"s","clips":[{"name":"x","cuts":[{"sprite":"a","ms":20},{"sprite":"b","ms":20}]}]})";
                uint32_t line = 0;
                if (SpriteSheet::parse(SHEET, sizeof(SHEET) - 1, &sheet, &line) != SpriteSheet::Result::OK ||
                    sheet.attachTexture(&textures[0], TEX, TEX) != SpriteSheet::Result::OK) { YR_LOG("[effect2d] capture sheet\n"); return false; }
                animation = makeShared<SpriteAnimation, true>();
                const SpriteSheet* sheets[1] = { &sheet };
                if (SpriteAnimation::parse(ANIM, sizeof(ANIM) - 1, animation.get(), &line) != SpriteAnimation::Result::OK ||
                    animation->attachSheets(sheets, 1) != SpriteAnimation::Result::OK) { YR_LOG("[effect2d] capture anim\n"); return false; }
                EffectBuilder b;
                EffectEmitterDesc d;
                d.life = 10.0f;
                d.size = 1.0f;
                b.burst(b.emitter(d), 0, 1);
                if (b.build(&effects[2]) != EffectBuilder::Result::OK) { return false; }
                for (uint32_t i = 0; i < 2; ++i) {
                    SpriteAnimRenderer& r = renderers[i];
                    Transform2D<>& t = poses[i];
                    t.setLocalPosition(vec2(90.0f + 130.0f * float(i), 290));
                    t.setLocalRotation(complex::rotation(i ? 0.5f : -0.35f));
                    t.setLocalScale(i ? vec2(-14, 9) : vec2(12, 10));
                    r.item.source.attachTo(&t);
                    if (!r.setAnimation(animation, pipe, SpriteMode::BLENDED, &nearest)) { return false; }
                    r.setColor(0xC0FF80FFu);
                    r.animator.play("x");
                    if (!r.tick(i * 20 * MS) || !scene.add(&r.item)) { return false; }
                    AfterimageLook2D look;
                    look.sampler = nearest;
                    EffectPlayer& p = players[2 + i];
                    Afterimage2D& a = afterimages[2 + i];
                    p.setEffect(&effects[2]);
                    p.setPosition(vec3(t.getGlobalPosition().x + 320.0f, 290, 0));
                    if (!look.capture(r) || !a.create(pipe, scene) || !a.setLook(look) || !p.play(1)) { YR_LOG("[effect2d] capture %u\n", i); return false; }
                    p.update(MS);
                    if (!a.update(p, 0) || a.count() != 1) { YR_LOG("[effect2d] capture update %u\n", i); return false; }
                }
                textures[1] = Texture();   // 찍은 뒤 놓음
                return true;
            }

            bool checkCapture(uint32_t frame, const uint8_t* px, uint32_t rowBytes) const {
                int apart = 0;
                uint32_t drawn[2] = {}, off = 0;
                for (uint32_t y = 220; y < 360; ++y) {
                    for (uint32_t x = 0; x < 320; ++x) {
                        const uint8_t* a = px + size_t(y) * rowBytes + size_t(x) * 4;
                        const uint8_t* b = a + 1280;
                        int d = 0;
                        for (int k = 0; k < 3; ++k) { d = yr::max(d, std::abs(int(a[k]) - int(b[k]))); }
                        apart = yr::max(apart, d);
                        off += d > 4 ? 1u : 0u;
                        if (a[0] != 32 || a[1] != 64 || a[2] != 96) { ++drawn[x / 160]; }
                    }
                }
                YR_LOG("[effect2d] f%u capture: max diff %d off %u drawn %u %u\n", frame, apart, off, drawn[0], drawn[1]);
                return off <= 8 && drawn[0] > 2000 && drawn[1] > 2000;   // 320 px 떨어진 float 반올림으로 모서리 몇 점은 다를 수 있음
            }

            void updateGallery(uint32_t frame) {
                const uint64_t dt = 1000000000ull / 60;
                const auto runner = stage.find(StageKey("runner"));
                const auto t = runner.getComponent<StageTransform2D>();
                const auto anim = runner.getComponent<StageSpriteAnim2D>();
                const auto fx = runner.getComponent<StageEffect2D>();
                if (!t || !anim || !fx) { failed = true; return; }
                const float phase = float(frame) / 60.0f * 2.4f;
                t->transform->setLocalPosition(vec2(530.0f - 75.0f * std::cos(phase), 200));
                t->transform->setLocalScale(vec2(std::sin(phase) < 0.0f ? -1.0f : 1.0f, 1));
                AfterimageLook2D look;
                if (look.capture(*anim->renderer) && !fx->setLook(look)) { failed = true; }
                for (const char* key : { "hit", "explosion", "runner" }) {
                    if (key[0] != 'r' && frame % 72 == 1) {
                        const auto x = stage.find(StageKey(key)).getComponent<StageEffect2D>();
                        if (x) { x->play(); }
                    }
                    step(key, dt);
                }
            }

            // ── 흐름·녹음(FX1d) ─────────────────────────────────────────────────────
            static constexpr uint32_t SURFACES = 18, FIELD = 32, COLOR_W = 128, COLOR_H = 32, SIDE = 96;

            /// 파티클 하나. uv 는 텍스처 전체에 대한 비율.
            struct Surface {
                EffectSurface2D surface;
                /// 시트(컷 넷, 넷째는 좌우로 뒤집힘)의 컷 진행. 음수면 시트 없이 텍스처 전체.
                float frame = -1.0f;
                float dissolve = 0.0f, additive = 0.0f, angle = 0.0f;
                uint64_t age = 100 * MS, period = 0;
                float side = float(SIDE);
                /// CPU 와 비교하지 않는 것(내장 잡음).
                bool loose = false;
            };

            static float wave(float x, float y, float a, float b, float c) { return 0.5f + 0.5f * std::sin(6.2831853f * (x * a + y * b) + c); }

            /// 텍스처 한 장의 바이트(k: 0 색, 1 방향, 2 녹음 잡음). 방향·잡음은 되풀이해도 이어집니다.
            static void surfaceTexel(uint32_t k, uint32_t x, uint32_t y, uint8_t out[4]) {
                const float u = (float(x) + 0.5f) / float(k ? FIELD : COLOR_W), v = (float(y) + 0.5f) / float(k ? FIELD : COLOR_H);
                float c[4] = { 0, 0, 0, 1 };
                if (k == 0) {
                    c[0] = wave(u, v, 4, 1, 0.3f); c[1] = wave(u, v, 8, -1, 1.0f); c[2] = wave(u, v, 3, 2, 2.0f); c[3] = 0.4f + 0.6f * wave(u, v, 5, 1, 4.0f);
                }
                else if (k == 1) { c[0] = wave(u, v, 1, 1, 0.5f); c[1] = wave(u, v, 1, -1, 2.0f); }
                else { c[0] = wave(u, v, 1, 1, 0.0f) * 0.5f + wave(u, v, -1, 1, 1.0f) * 0.5f; }
                for (int i = 0; i < 4; ++i) { out[i] = uint8_t(c[i] * 255.0f + 0.5f); }
            }

            /// 선형 표본(0~1). repeat 가 아니면 가장자리로 자름.
            static vec4 sampled(uint32_t k, float u, float v, bool repeat) {
                const int w = int(k ? FIELD : COLOR_W), h = int(k ? FIELD : COLOR_H);
                const float x = u * float(w) - 0.5f, y = v * float(h) - 0.5f;
                const float x0 = std::floor(x), y0 = std::floor(y);
                vec4 sum(0, 0, 0, 0);
                for (int i = 0; i < 4; ++i) {
                    int tx = int(x0) + (i & 1), ty = int(y0) + (i >> 1);
                    if (repeat) { tx = ((tx % w) + w) % w; ty = ((ty % h) + h) % h; }
                    else { tx = yr::max(0, yr::min(tx, w - 1)); ty = yr::max(0, yr::min(ty, h - 1)); }
                    uint8_t t[4];
                    surfaceTexel(k, uint32_t(tx), uint32_t(ty), t);
                    const float weight = ((i & 1) ? x - x0 : 1.0f - (x - x0)) * ((i >> 1) ? y - y0 : 1.0f - (y - y0));
                    sum = sum + vec4(t[0], t[1], t[2], t[3]) * (weight / 255.0f);
                }
                return sum;
            }

            /// 컷 안으로 자른 색(미리 곱한 알파).
            static vec4 cellColor(float u, float v, const vec4& c) {
                const float ix = 0.5f / float(COLOR_W), iy = 0.5f / float(COLOR_H);
                u = yr::min(yr::max(u, yr::min(c.x, c.z) + ix), yr::max(c.x, c.z) - ix);
                v = yr::min(yr::max(v, yr::min(c.y, c.w) + iy), yr::max(c.y, c.w) - iy);
                const vec4 t = sampled(0, u, v, false);
                return vec4(t.x * t.w, t.y * t.w, t.z * t.w, t.w);
            }

            static vec4 cut(int i) { return i == 3 ? vec4(1.0f, 0, 0.75f, 1) : vec4(0.25f * float(i), 0, 0.25f * float(i + 1), 1); }

            /// 사각형 안의 점(0~1)의 색(미리 곱한 알파).
            static vec4 expected(const Surface& c, float x, float y) {
                const EffectSurface2D& f = c.surface;
                const float at = yr::max(c.frame, 0.0f);
                const int now = yr::min(int(at), 3), after = yr::min(now + 1, 3);
                const vec4 a = c.frame < 0.0f ? vec4(0, 0, 1, 1) : cut(now), b = c.frame < 0.0f ? a : cut(after);
                const float u = a.x + (a.z - a.x) * x, v = a.y + (a.w - a.y) * y;
                vec4 t;
                if (f.flow == EffectFlow::FLIPBOOK) {
                    const float ratio = now == 3 ? 0.0f : std::floor((at - float(now)) * 255.0f + 0.5f) / 255.0f;
                    const float u1 = b.x + (b.z - b.x) * x, v1 = b.y + (b.w - b.y) * y;
                    const vec4 m0 = sampled(1, u, v, true), m1 = sampled(1, u1, v1, true);
                    const float s = f.flowTexture ? f.flowStrength : 0.0f;
                    const auto push = [s](float m, float size) { return (m * 255.0f - 128.0f) / 127.0f * s * std::fabs(size); };
                    const vec4 p = cellColor(u - push(m0.x, a.z - a.x) * ratio, v - push(m0.y, a.w - a.y) * ratio, a);
                    const vec4 q = cellColor(u1 + push(m1.x, b.z - b.x) * (1.0f - ratio), v1 + push(m1.y, b.w - b.y) * (1.0f - ratio), b);
                    t = p * (1.0f - ratio) + q * ratio;
                }
                else if (f.flow == EffectFlow::MAP) {
                    const vec4 m = sampled(1, x * f.flowScale, y * f.flowScale, true);
                    const float dx = (m.x * 255.0f - 128.0f) / 127.0f * f.flowStrength * (a.z - a.x), dy = (m.y * 255.0f - 128.0f) / 127.0f * f.flowStrength * (a.w - a.y);
                    const double turns = c.period ? double(c.age) / double(c.period) : 0.0;
                    const float p0 = float(turns - std::floor(turns)), p1 = p0 < 0.5f ? p0 + 0.5f : p0 - 0.5f, k = std::fabs(1.0f - 2.0f * p0);
                    t = cellColor(u - dx * (p0 - 0.5f), v - dy * (p0 - 0.5f), a) * (1.0f - k) + cellColor(u - dx * (p1 - 0.5f), v - dy * (p1 - 0.5f), a) * k;
                }
                else {
                    t = sampled(0, u, v, false);
                    t = vec4(t.x * t.w, t.y * t.w, t.z * t.w, t.w);
                }
                vec4 rgb(t.x * TINT.x, t.y * TINT.y, t.z * TINT.z, 0);
                float alpha = TINT.w;
                if (f.dissolve) {
                    const float amount = std::floor(c.dissolve * 255.0f + 0.5f) / 255.0f, soft = f.dissolveSoftness, edge = f.dissolveEdge;
                    const float n = sampled(2, x * f.dissolveScale, y * f.dissolveScale, true).x - amount * (1.0f + soft + edge);
                    alpha *= yr::min(yr::max((n + edge) / soft + 1.0f, 0.0f), 1.0f);
                    const float g = edge > 0.0f ? yr::min(yr::max(-n / edge, 0.0f), 1.0f) * f.dissolveEdgeColor.w : 0.0f;
                    rgb = rgb * (1.0f - g) + f.dissolveEdgeColor * (t.w * g);
                }
                return vec4(rgb.x * alpha, rgb.y * alpha, rgb.z * alpha, t.w * alpha * (1.0f - std::floor(c.additive * 255.0f + 0.5f) / 255.0f));
            }

            static vec2 surfaceAt(uint32_t i) { return vec2(56.0f + 104.0f * float(i % 6), 60.0f + 116.0f * float(i / 6)); }

            bool setupSurface() {
                for (uint32_t k = 0; k < 3; ++k) {
                    Array<uint8_t> bytes;
                    TextureCreationOptions to;
                    to.format = TextureFormat::RGBA8_UNORM;
                    to.width = k ? FIELD : COLOR_W;
                    to.height = k ? FIELD : COLOR_H;
                    bytes.resize(size_t(to.width) * to.height * 4);
                    for (uint32_t i = 0; i < to.width * to.height; ++i) { surfaceTexel(k, i % to.width, i / to.width, bytes.data() + size_t(i) * 4); }
                    to.data = bytes.data();
                    fields[k] = Graphics::createTexture(to);
                    if (!fields[k]) { YR_LOG("[effect2d] fields\n"); return false; }
                }
                static const char SHEET[] = R"({"texture":"grid","sprites":{"a":{"rect":[0,0,32,32]},"b":{"rect":[32,0,64,32]},"c":{"rect":[64,0,96,32]},"d":{"rect":[128,0,96,32]}}})";
                uint32_t line = 0;
                if (SpriteSheet::parse(SHEET, sizeof(SHEET) - 1, &sheet, &line) != SpriteSheet::Result::OK ||
                    sheet.attachTexture(&fields[0], COLOR_W, COLOR_H) != SpriteSheet::Result::OK) { YR_LOG("[effect2d] sheet\n"); return false; }

                Surface* c = surfaces;
                // 0~4 플립북: 섞기만, 움직임, 뒤집힌 컷으로 넘어감, 끝 컷, 음수 세기.
                for (uint32_t i = 0; i < 5; ++i) {
                    const float FRAME[5] = { 0.4f, 1.3f, 2.6f, 7.0f, 0.75f };
                    c[i].surface.flow = EffectFlow::FLIPBOOK;
                    c[i].surface.flowTexture = i ? &fields[1] : nullptr;
                    c[i].surface.flowStrength = i == 4 ? -0.3f : 0.2f;
                    c[i].frame = FRAME[i];
                }
                // 5~9 흐름 지도: 위상 셋, 뒤집힌 컷, 9 분 된 나이.
                for (uint32_t i = 5; i < 10; ++i) {
                    c[i].surface.flow = EffectFlow::MAP;
                    c[i].surface.flowTexture = &fields[1];
                    c[i].surface.flowStrength = 0.3f;
                    c[i].surface.flowScale = i == 6 ? 2.0f : 1.0f;
                    c[i].period = (i == 5 ? 1000 : i == 6 ? 160 : 700) * MS;
                    c[i].frame = i == 8 ? 3.0f : i == 7 ? 1.0f : -1.0f;
                    if (i == 9) { c[i].age = 540250ull * MS; }
                }
                // 10~13 녹음과 함께 쓰기.
                for (uint32_t i = 10; i < 14; ++i) {
                    c[i].surface.dissolve = true;
                    c[i].surface.dissolveTexture = &fields[2];
                    c[i].surface.dissolveScale = i == 11 ? 2.0f : 1.0f;
                    c[i].surface.dissolveSoftness = 0.3f;
                    c[i].surface.dissolveEdge = i == 10 ? 0.0f : 0.2f;
                    c[i].surface.dissolveEdgeColor = vec4(1, 0.5f, 0.1f, 0.8f);
                    c[i].dissolve = i == 10 ? 0.4f : 0.5f;
                    c[i].additive = i == 11 ? 0.6f : 0.0f;
                    c[i].angle = i == 12 ? 0.5f : 0.0f;
                }
                c[12].surface.flow = EffectFlow::FLIPBOOK;
                c[12].surface.flowTexture = &fields[1];
                c[12].surface.flowStrength = 0.2f;
                c[12].frame = 0.5f;
                c[12].side = 72.0f;   // 돌려도 옆 칸에 닿지 않게
                c[13].surface.flow = EffectFlow::MAP;
                c[13].surface.flowTexture = &fields[1];
                c[13].surface.flowStrength = 0.3f;
                c[13].period = 300 * MS;
                // 14~17 내장 잡음: 정도 0·0.5·1, 흐름.
                for (uint32_t i = 14; i < 17; ++i) {
                    c[i].surface.dissolve = true;
                    c[i].surface.dissolveSoftness = 0.0f;
                    c[i].surface.dissolveEdge = i == 14 ? 0.1f : 0.0f;
                    c[i].dissolve = 0.5f * float(i - 14);
                    c[i].loose = true;
                }
                c[17].surface.flow = EffectFlow::MAP;
                c[17].surface.flowStrength = 0.3f;
                c[17].period = 400 * MS;
                c[17].loose = true;

                for (uint32_t i = 0; i < SURFACES; ++i) {
                    const vec2 at = surfaceAt(i);
                    EffectBuilder b;
                    EffectEmitterDesc d = still(at.x, at.y);
                    d.life = EffectBuilder::MAX_LIFE_SECONDS;
                    d.size = vec4(c[i].side, c[i].side, 0, 0);
                    d.rotation = c[i].angle;
                    d.additive = c[i].additive;
                    const uint32_t e = b.emitter(d);
                    b.burst(e, 0, 1);
                    b.frameOverLife(e, yr::max(c[i].frame, 0.0f));
                    b.dissolveOverLife(e, c[i].dissolve);
                    EffectDraw2D draw;
                    if (c[i].frame >= 0.0f) {
                        draw.sheet = &sheet;
                        draw.spriteCount = 4;
                    }
                    draw.flowPeriodNs = c[i].period;
                    if (b.build(&surfaceEffects[i]) != EffectBuilder::Result::OK) { YR_LOG("[effect2d] surface build %u\n", i); return false; }
                    EffectPlayer& p = surfacePlayers[i];
                    p.setEffect(&surfaceEffects[i]);
                    if (!p.play(i)) { return false; }
                    p.update(c[i].age);
                    if (!surfaceMaterials[i].setTexture(&fields[0]) || !surfaceMaterials[i].create(pipe, c[i].surface) || !surfaceBatches[i].update(p, 0, draw)) {
                        YR_LOG("[effect2d] surface %u (%u)\n", i, unsigned(Graphics::lastResult()));
                        return false;
                    }
                    surfaceBatches[i].apply(&surfaceItems[i]);
                    surfaceItems[i].setMaterial(&surfaceMaterials[i]);
                    if (!scene.add(&surfaceItems[i])) { return false; }
                }
                return true;
            }

            bool checkSurface(uint32_t frame, const uint8_t* px, uint32_t rowBytes) const {
                bool ok = true;
                for (uint32_t i = 0; i < SURFACES; ++i) {
                    const Surface& c = surfaces[i];
                    Surface plain;   // 흐름·녹음 없는 그림
                    const vec2 center = surfaceAt(i);
                    const float cs = std::cos(c.angle), sn = std::sin(c.angle);
                    int worst = 0;
                    uint32_t fails = 0, inside = 0, untouched = 0, moved = 0;
                    const int half = int(SIDE) / 2 + 2;
                    for (int y = -half; y < half; ++y) {
                        for (int x = -half; x < half; ++x) {
                            const float dx = float(x) + 0.5f, dy = float(y) + 0.5f;
                            const float lx = (cs * dx + sn * dy) / c.side + 0.5f, ly = (-sn * dx + cs * dy) / c.side + 0.5f;
                            const float edge = yr::min(yr::min(lx, 1.0f - lx), yr::min(ly, 1.0f - ly)) * c.side;
                            if (edge < 0.02f) { continue; }
                            ++inside;
                            const uint8_t* p = px + size_t(int(center.y) + y) * rowBytes + size_t(int(center.x) + x) * 4;
                            const vec4 want = expected(c.loose ? plain : c, lx, ly);
                            int off = 0, bare = 0;
                            for (int k = 0; k < 3; ++k) {
                                const float w = yr::min((&want.x)[k] + CLEAR[k] * (1.0f - want.w), 1.0f) * 255.0f;
                                off = yr::max(off, std::abs(int(p[k]) - int(std::lround(w))));
                                bare = yr::max(bare, std::abs(int(p[k]) - int(std::lround(CLEAR[k] * 255.0f))));
                            }
                            worst = yr::max(worst, off);
                            fails += off > 4 ? 1u : 0u;
                            moved += off > 8 ? 1u : 0u;
                            untouched += bare == 0 ? 1u : 0u;
                        }
                    }
                    bool good = inside > 4000 && fails == 0;
                    if (i == 15) { good = untouched > inside * 4 / 10 && untouched < inside * 6 / 10; }
                    else if (i == 16) { good = untouched == inside; }
                    else if (i == 17) { good = moved > inside / 10; }
                    YR_LOG("[effect2d] f%u surface %u: max diff %d failed %u of %u, bare %u, moved %u%s\n", frame, i, worst, fails, inside, untouched, moved, good ? "" : "  FAIL");
                    ok = ok && good;
                }
                return ok;
            }

            struct File { AssetType type; const char* path; const char* text; };

            /// 메모리 팩(항목은 (타입, 경로) 순이어야 함). 팩은 떼지 않으므로 bytes 는 프로그램 끝까지 살아야 합니다.
            static bool attach(const File* files, uint32_t n, Array<uint8_t>* bytes) {
                String chars("e2", 3);   // 묶음 이름 "e2" + NUL
                Array<uint32_t> pathAt;
                size_t raw = 0;
                for (uint32_t i = 0; i < n; ++i) {
                    pathAt.pushBack(uint32_t(chars.size()));
                    chars.append(files[i].path);
                    chars.pushBack('\0');
                    raw += std::strlen(files[i].text);
                }
                const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + n * sizeof(PackEntry) + chars.size();
                const size_t dataAt = (tables + 7) & ~size_t(7);
                bytes->assign(dataAt + raw, 0);
                const PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, bytes->size(), 1, 1, n, uint32_t(chars.size()) };
                const PackBundle bundle{ 0, 2, 0, 1 };
                const PackRegion region{ PackCodec::NONE, 0, dataAt, raw, raw };
                uint8_t* out = bytes->data();
                std::memcpy(out, &h, sizeof(h)); out += sizeof(h);
                std::memcpy(out, &bundle, sizeof(bundle)); out += sizeof(bundle);
                std::memcpy(out, &region, sizeof(region)); out += sizeof(region);
                uint64_t off = 0;
                for (uint32_t i = 0; i < n; ++i) {
                    const size_t len = std::strlen(files[i].text);
                    const PackEntry e{ files[i].type, pathAt[i], uint32_t(std::strlen(files[i].path)), 0, off, len };
                    std::memcpy(out, &e, sizeof(e)); out += sizeof(e);
                    std::memcpy(bytes->data() + dataAt + off, files[i].text, len);
                    off += len;
                }
                std::memcpy(out, chars.data(), chars.size());
                return attachAssetPack(bytes->data(), bytes->size());
            }

            /// 장을 놓습니다. 부품은 멈춰 두고 step 으로만 진행합니다(매 프레임 도는 갱신은 실제 dt 라서).
            bool placeStage(const char* path) {
                static bool attached = false;
                if (!attached) {
                    const File files[] = { { AssetType::STAGE, "t/cases.yrstage", STAGE }, { AssetType::STAGE, "t/flame.yrstage", STAGE_FLAME },
                                           { AssetType::STAGE, "t/flow.yrstage", STAGE_FLOW }, { AssetType::STAGE, "t/gallery.yrstage", STAGE_GALLERY },
                                           { AssetType::EFFECT, "t/a.yreffect", EFFECT_A }, { AssetType::EFFECT, "t/after.yreffect", EFFECT_AFTER },
                                           { AssetType::EFFECT, "t/b.yreffect", EFFECT_BEFORE }, { AssetType::EFFECT, "t/puff_cut.yreffect", EFFECT_PUFF_CUT } };
                    if (!attachAssetPack(effects_pack_yrpack, effects_pack_yrpack_size) || !attach(files, 8, &packBytes())) {
                        YR_LOG("[effect2d] pack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                assets = makeUnique<AssetManager>(0u);
#else
                assets = makeUnique<AssetManager>(1u);
#endif
                assets->enableReload();
                assets->addLoader<StageRecord>();
                assets->addLoader<Material2DAsset>();
                assets->addLoader<Texture>();
                assets->addLoader<SpriteSheet>();
                assets->addLoader<SpriteAnimation>();
                assets->addLoader<EffectAsset>();
                context = makeUnique<StageScene2DContext>(&scene, &pipe);
                effectContext = makeUnique<StageEffect2DContext>(*context);
                if (!context->registerParts(registry) || !effectContext->registerParts(registry)) { YR_LOG("[effect2d] registerParts\n"); return false; }
                if (!stage.loadSync(*assets, path, registry) || stage.failures() != 0) {
                    YR_LOG("[effect2d] stage state %u reason %u result %u detail %u failures %u\n", unsigned(stage.state()), unsigned(stage.lastReason()),
                           unsigned(stage.loadResult()), stage.loadDetail(), stage.failures());
                    return false;
                }
                Manager<StageEffect2D>::each(+[](void*, void* part, const Entity&) { static_cast<StageEffect2D*>(part)->player().pause(); }, nullptr);
                return true;
            }
            static Array<uint8_t>& packBytes() {
                static Array<uint8_t> bytes;
                return bytes;
            }

            EffectPlayer* step(const char* key, uint64_t ns) {
                const Entity e = stage.find(StageKey(key));
                const auto part = e.getComponent<StageEffect2D>();
                if (!part) { failed = true; return nullptr; }
                part->player().resume();
                part->update(size_t(ns), e);
                part->player().pause();
                return &part->player();
            }

            /// 코드로 놓은 쪽: 애셋의 정의·그리기를 재생기·묶음·머티리얼에 손으로(부품이 하는 일).
            bool placeCode(uint32_t at, const char* path, uint64_t seed, const vec2& position, float angle, uint32_t frames, const vec4& color, int32_t priority) {
                AssetReceipt<EffectAsset> receipt;
                assets->order<EffectAsset>(path, &receipt);
                assets->wait(receipt.order());
                if (!receipt.ref()) { YR_LOG("[effect2d] %s: result %u detail %u\n", path, unsigned(receipt.result()), receipt.detail()); return false; }
                codeAssets[at] = receipt.ref();
                const EffectAsset& a = *codeAssets[at];
                EffectPlayer& p = codePlayers[at];
                p.setEffect(&a.effect());
                p.setPosition(vec3(position.x, position.y, 0));
                p.setAngle(angle);
                if (!p.play(seed)) { return false; }
                for (uint32_t f = 0; f < frames; ++f) { p.update(20 * MS); }
                for (uint32_t i = 0; i < p.emitterCount(); ++i) {
                    const EffectAsset::Draw& d = a.draws()[i];
                    const uint32_t k = at * 2 + i;
                    if (!codeMaterials[k].create(pipe) || !codeMaterials[k].setColor(color) ||
                        !codeMaterials[k].setTexture(d.draw.sheet ? d.draw.sheet->texture() : nullptr) || !codeBatches[k].update(p, i, d.draw)) { return false; }
                    codeBatches[k].apply(&codeItems[k]);
                    codeItems[k].setMaterial(&codeMaterials[k]);
                    codeItems[k].setSortPriority(int16_t(priority + d.priority));
                    if (at == 0) { codeItems[k].setScissorRect(452, 8, 80, 84); }
                    if (!scene.add(&codeItems[k])) { return false; }
                }
                return true;
            }

            bool setupStage() {
                if (!placeStage("t/cases.yrstage")) { return false; }
                // a: 20 ms 씩 20 번. 신호 40 ms 는 두 번째에. 사이에 화면 밖(멈춤)이었던 것은 결과에 남지 않습니다.
                bool ok = true;
                for (uint32_t f = 0; f < 20 && ok; ++f) {
                    if (f == 10) {
                        effectContext->setVisibleArea(AABB2D(vec2(0, 0), vec2(200, 200)));
                        const uint64_t before = stage.find(StageKey("a")).getComponent<StageEffect2D>()->player().time();
                        for (uint32_t k = 0; k < 5; ++k) {
                            const EffectPlayer* p = step("a", 20 * MS);
                            ok = ok && p && p->time() == before && p->signals().empty();
                        }
                        if (!ok) { YR_LOG("[effect2d] offscreen pause\n"); }
                        effectContext->setVisibleArea(AABB2D(vec2(500, 0), vec2(640, 200)));
                    }
                    const EffectPlayer* p = step("a", 20 * MS);
                    const bool hit = p && p->signals().size() == 1 && p->signals()[0].id == timelineId("boom");
                    if (!p || hit != (f == 1) || p->time() != (f + 1) * 20 * MS) { YR_LOG("[effect2d] part a step %u\n", f); ok = false; }
                }
                effectContext->setVisibleArea(AABB2D());
                // b: 돌다가 다시 읽기 → 처음부터 새 정의로. c 는 재생하지 않던 것이라 그대로 안 돎.
                for (uint32_t f = 0; f < 7 && ok; ++f) { ok = step("b", 20 * MS) != nullptr; }
                const EffectAsset* address = stage.find(StageKey("b")).getComponent<StageEffect2D>()->effect.get();
                Array<uint8_t>& bytes = packBytes();
                const size_t length = std::strlen(EFFECT_BEFORE);
                size_t at = 0;
                while (at + length <= bytes.size() && std::memcmp(bytes.data() + at, EFFECT_BEFORE, length)) { ++at; }
                if (!ok || std::strlen(EFFECT_AFTER) != length || at + length > bytes.size()) { YR_LOG("[effect2d] reload source\n"); return false; }
                std::memcpy(bytes.data() + at, EFFECT_AFTER, length);
                Array<AssetId> ids;
                ids.pushBack(AssetId{ AssetType::EFFECT, String("t/b.yreffect") });
                uint32_t done = 0;
                assets->reload(ids, [&done](const AssetReloadReport& r) { done = r.swapped.size() == 1 && r.failed.empty() ? 1u : 2u; });
                for (uint32_t k = 0; k < 5000 && !done; ++k) {
                    assets->pump();
                    if (!done) { sleepFor(Duration::ms(1)); }
                }
                std::memcpy(bytes.data() + at, EFFECT_BEFORE, length);   // 같은 프로세스에서 블록을 다시 세울 때를 위해
                for (uint32_t f = 0; f < 15 && ok; ++f) {
                    const EffectPlayer* p = step("b", 20 * MS);
                    ok = p && p->time() == (f + 1) * 20 * MS;
                }
                const EffectPlayer* idle = step("c", 20 * MS);
                const auto b = stage.find(StageKey("b")).getComponent<StageEffect2D>();
                if (done != 1 || !ok || b->effect.get() != address || !b->live || !idle || idle->isPlaying() || idle->aliveCount()) {
                    YR_LOG("[effect2d] reload done %u ok %u live %u\n", done, unsigned(ok), unsigned(b->live));
                    return false;
                }
                return placeCode(0, "t/a.yreffect", 21, vec2(490, 50), 0.6f, 20, vec4(0.5f, 1, 0.75f, 0.8f), 4) &&
                       placeCode(1, "t/after.yreffect", 22, vec2(490, 150), 0.0f, 15, vec4(1, 1, 1, 1), 0);
            }

            bool setupFlame() {
                camera.setLocalUniformScale(1.0f / 3.0f);
                view.camera.attachTo(&camera);
                return placeStage("t/flame.yrstage");
            }

            PassGraph* target = nullptr;
            SpritePipeline pipe;
            Texture textures[2];   // 곱하지 않은 알파, 미리 곱한 알파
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
            // 장 부품과 그 짝(코드). 애셋이 부품·재생기보다 오래 살게 먼저.
            UniquePtr<AssetManager> assets;
            AssetRef<EffectAsset> codeAssets[2];
            EffectPlayer codePlayers[2];
            EffectMaterial2D codeMaterials[4];
            EffectBatch2D codeBatches[4];
            RenderItem2D<> codeItems[4];
            // 흐름·녹음(FX1d).
            Texture fields[3];
            Surface surfaces[SURFACES];
            Effect surfaceEffects[SURFACES];
            EffectPlayer surfacePlayers[SURFACES];
            EffectMaterial2D surfaceMaterials[SURFACES];
            EffectBatch2D surfaceBatches[SURFACES];
            RenderItem2D<> surfaceItems[SURFACES];
            // 잔상(FX1e). 씬의 항목이 자기 원본보다 먼저 사라지게 뒤쪽에.
            AssetRef<SpriteAnimation> animation;
            Transform2D<> poses[2];
            SpriteAnimRenderer renderers[2];
            Afterimage2D afterimages[4];
            UniquePtr<RenderItem2D<>> dummy;
            StageRegistry registry;
            UniquePtr<StageScene2DContext> context;
            UniquePtr<StageEffect2DContext> effectContext;
            Stage stage;
            Array<Quad> quads;
            bool failed = false;
        };
    }

    GpuTestBlock* createEffect2DBlock() { return new Effect2DBlock(); }
}
#endif // YR_EFFECT
