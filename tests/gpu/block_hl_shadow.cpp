// hl_shadow 블록(spec-32 HLb): 높이장 그림자의 기준 판(Lighting2D Shadow2DMode::REFERENCE)을 같은 식의 CPU 판(hl_shadow_cpu.h)과 견줍니다.
// 카메라 항등(월드 = 화면 픽셀), G 버퍼는 화면 + 사방 12.5% 띠(800×450, 화면 원점 (80,45)).
//   바닥   LIT SDF 사각형이 G 버퍼 전체(높이 0, 회색) — 우선순위 −1 로 먼저
//   기둥   SDF 사각형 24×24 높이 60: (200,120)·(440,110)·(380,260), 띠에만 있는 화면 밖 (−40,200)
//   벽     폴리라인 (240,250)–(320,250) 폭 12·BUTT 높이 40
//   경사   LIT 스프라이트 (500,200) 64×32, 높이 텍스처 x 경사 0→30(법선은 기울기에서)
// 빛: 점광 (320,180) 높이 80 범위 320 반지름 6, 스폿 (60,330) 높이 70 범위 400 오른쪽 위로 반각 0.4·0.9 반지름 4, 방향광 (1, 0.5) 쪽으로
// 고도 30° 각반지름 0.03, 환경광 0.1. 기준 판 품질 16 표본·1 텍셀.
// 장면은 코드에 둡니다(spec-53 J2D-6): 그림자 예산·품질·높이장 크기·판마다의 환경 변수(YR_HL_SHADOW 등)가 Lighting2D 설정이라 장 부품
// (Lighting2D 는 ambient·shadow·heightMargin 만)으로는 다 놓을 수 없습니다.
// 검사(4 픽셀마다, 가장자리 2 px 뺌): 성분 차 TOLERANCE 넘는 픽셀이 ALLOW_RATIO 이하(표본 경계의 부동소수 뒤집힘), 그림자 든 픽셀 수 ≥ MIN_SHADOWED.
// R16F 모의(로그만): 같은 높이장으로 주 경로(점·스폿 극좌표 누적 최솟값, 방향광 회전 격자 누적 최댓값)를 fp32·fp16 으로 — 반지름 0 기준 판과의
// 판정 뒤집힘 비율과 fp16↔fp32 다름 비율.
// 판 hl_shadow_horizon(YR_HL_SHADOW=horizon, spec-32 HLc): 같은 장면을 Shadow2DMode::HORIZON 으로 그려 같은 식의 CPU 주 경로(hl_shadow_cpu.h
// Horizon — 방향광은 회전 격자, HLf)와 대조, 기준 판 대비 오차(빛마다 가시성 평균·최대 차, 0.5 판정 뒤집힘, 반그림자 픽셀 수 비)를 로그로.
// 방향광 격자는 방향광 예산을 1M 칸으로 줄여(기본 2M 이면 이 크기에서는 배율 1) 간격 배율 > 1, 줄이 1024 칸보다 김(이어 받기) — directionalShadowScale 이 CPU 배정과 같은지.
// 프레임 1 은 예산을 700k 칸으로 줄여 배분이 배율을 낮추는지(shadowScale < 1, 끈 빛 0 — HLe) 보고 프레임 2 부터 기본 예산으로 되돌림.
// 판 hl_shadow_horizon_fragment(YR_HL_SHADOW=horizon_fragment, spec-32 HLd): 같은 것을 Horizon2DPath::FRAGMENT(텍스처 ping-pong)로 —
// CPU 주 경로도 후보 기울기를 반정밀도로 견줌.
// 판 hl_shadow_horizon_wide·hl_shadow_horizon_fragment_wide(YR_HL_SHADOW=horizon_wide·horizon_fragment_wide, 앱 요청 E41): 점광·스폿을 화면 밖
// 멀리(범위 3000·3500 픽셀, 스폿은 구간이 ±π 를 넘음) 둠 — 칸이 G 버퍼가 보이는 구간에만 놓이고 줄이 1024 칸보다 긺. 기준 판 대비 0.5 판정
// 뒤집힘이 WIDE_FLIPS 이하인지도 봄(칸이 범위 전체에 1024 개면 3 픽셀 안팎이라 넘음).
#if defined(YR_LIGHT2D)   // YERM_LIGHT2D 를 끄면 블록이 없음
#include "yr_gputest.h"
#include "hl_shadow_cpu.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_transform.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/scene/yr_sprite.h"
#include "../../src/scene/yr_shape2d.h"
#include "../../src/scene/yr_light2d.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace yr {
    namespace {
        using namespace hlshadow;

        class HlShadowBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 3;
            static constexpr float ALLOW_RATIO = 0.005f;
            static constexpr int MIN_SHADOWED = 500;
            static constexpr int STRIDE = 4;
            static constexpr int SAMPLES = 16;
            static constexpr uint32_t W = 640, H = 360, GW = 800, GH = 450;
            static constexpr float OX = 80, OY = 45;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                return po;
            }

            ~HlShadowBlock() override {
                if (gbufferNode) { view.removeTarget(gbufferNode.get()); }
                lighting.clearTarget();
            }

            bool setup(PassGraph& node) override {
                if (node.getPass().width() != W || node.getPass().height() != H) { std::printf("[hl_shadow] size must be 640x360\n"); return false; }
                const char* modeEnv = std::getenv("YR_HL_SHADOW");
                fragment = modeEnv && (std::strcmp(modeEnv, "horizon_fragment") == 0 || std::strcmp(modeEnv, "horizon_fragment_wide") == 0);
                wide = modeEnv && (std::strcmp(modeEnv, "horizon_wide") == 0 || std::strcmp(modeEnv, "horizon_fragment_wide") == 0);
                horizon = fragment || wide || (modeEnv && std::strcmp(modeEnv, "horizon") == 0);
                if (!pipe.create()) { std::printf("[hl_shadow] pipeline\n"); return false; }
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                uint8_t ramp[64 * 4 * 4];
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 64; ++x) {
                        uint8_t* q = ramp + (y * 64 + x) * 4;
                        q[0] = uint8_t(std::lround(255.0f * float(x) / 63.0f)); q[1] = q[2] = 0; q[3] = 255;
                    }
                }
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = 64; to.height = 4; to.data = ramp;
                rampTex = Graphics::createTexture(to);
                if (!nearest || !rampTex) { std::printf("[hl_shadow] textures\n"); return false; }

                RenderPassCreationOptions go;
                go.width = GW; go.height = GH;
                go.color[0].format = TextureFormat::RGBA8_UNORM;
                go.color[0].sampledAfter = true;
                go.color[1].format = TextureFormat::RGBA16_FLOAT;
                go.color[1].sampledAfter = true;
                go.color[2].format = TextureFormat::RG8_UNORM;
                go.color[2].sampledAfter = true;
                RenderPass gp = Graphics::createRenderPass(go);
                if (!gp) { std::printf("[hl_shadow] gbuffer pass\n"); return false; }
                gbufferNode = makeUnique<PassGraph>(gp);

                bool ok = groundMat.create(pipe) && groundMat.setLit(true) && pillarMat.create(pipe) && pillarMat.setLit(true) && pillarMat.setHeight(60.0f) &&
                          wallMat.create(pipe) && wallMat.setLit(true) && wallMat.setHeight(40.0f) &&
                          slopeMat.create(pipe, SpriteMode::LIT) && slopeMat.setTexture(nullptr, &nearest) && slopeMat.setLightTextures(nullptr, &rampTex, nullptr) &&
                          slopeMat.setHeight(0.0f, 30.0f);
                const SdfShape ground = SdfShape::rect(vec2(320, 180), vec2(400, 225), GROUND);
                SdfShape pillars[4];
                for (int i = 0; i < 4; ++i) { pillars[i] = SdfShape::rect(PILLARS[i], vec2(12, 12), PILLAR); }
                const vec2 line[2] = { vec2(240, 250), vec2(320, 250) };
                Polyline pl;
                pl.points = line; pl.count = 2; pl.width = 12.0f; pl.color = PILLAR; pl.cap = LineCap::BUTT;
                ok = ok && groundR.setShapes(&ground, 1) && pillarR.setShapes(pillars, 4) && wallR.setLines(&pl, 1);
                groundR.item.setMaterial(&groundMat);
                groundR.item.setSortPriority(-1);
                pillarR.item.setMaterial(&pillarMat);
                wallR.item.setMaterial(&wallMat);
                Sprite s;
                s.position = vec2(500, 200); s.size = vec2(64, 32);
                ok = ok && slopeBatch.update(&s, 1);
                slopeBatch.apply(&slopeItem);
                slopeItem.setMaterial(&slopeMat);
                ok = ok && scene.add(&groundR.item) && scene.add(&pillarR.item) && scene.add(&wallR.item) && scene.add(&slopeItem);
                if (!ok) { std::printf("[hl_shadow] objects\n"); return false; }

                // 빛(CPU 판과 같은 값).
                const Light* L = lights();
                ok = pointL.setType(LightType::POINT) && pointL.setColor(L[1].color) && pointL.setHeight(L[1].pos.z) && pointL.setRange(L[1].range) &&
                     pointL.setSourceRadius(L[1].radius) &&
                     spotL.setType(LightType::SPOT) && spotL.setColor(L[2].color) && spotL.setHeight(L[2].pos.z) && spotL.setRange(L[2].range) &&
                     spotL.setSpotAngles(0.4f, 0.9f) && spotL.setSourceRadius(L[2].radius) &&
                     dirL.setType(LightType::DIRECTIONAL) && dirL.setColor(L[0].color) && dirL.setElevation(PI / 6.0f) && dirL.setSourceRadius(L[0].radius);
                pointTf.setLocalPosition(vec2(L[1].pos.x, L[1].pos.y));
                pointL.source.attachTo(&pointTf);
                spotTf.setLocalPosition(vec2(L[2].pos.x, L[2].pos.y));
                spotTf.setLocalRotation(complex(L[2].dir.x, L[2].dir.y));
                spotL.source.attachTo(&spotTf);
                const float dl = std::sqrt(1.25f);
                dirTf.setLocalRotation(complex(1.0f / dl, 0.5f / dl));
                dirL.source.attachTo(&dirTf);
                ok = ok && scene.addLight(&dirL) && scene.addLight(&pointL) && scene.addLight(&spotL);
                const ScenePass gk = pipe.gbuffer();
                ok = ok && view.addScene(&scene) && view.addTarget(gbufferNode.get(), 0, &gk, 1) &&
                     lighting.setShadowMode(horizon ? Shadow2DMode::HORIZON : Shadow2DMode::REFERENCE) && lighting.create() &&
                     lighting.setReferenceQuality(SAMPLES, 1.0f) && lighting.getShadowMode() == (horizon ? Shadow2DMode::HORIZON : Shadow2DMode::REFERENCE) &&
                     lighting.setAmbient(vec3(0.1f, 0.1f, 0.1f)) && lighting.setSources(gp.colorTarget(0), gp.colorTarget(1), gp.colorTarget(2)) &&
                     lighting.setTarget(&node, 0);
                lighting.setView(&view);
                lighting.setGBufferNode(gbufferNode.get());
                if (fragment) { ok = ok && lighting.setHorizonPath(Horizon2DPath::FRAGMENT) && lighting.getHorizonPath() == Horizon2DPath::FRAGMENT; }
                // 거절 길.
                const bool rejects = ok && !lighting.setReferenceQuality(0, 1.0f) && !lighting.setReferenceQuality(16, 0.1f) &&
                                     !dirL.setSourceRadius(1.0f) && !pointL.setSourceRadius(-1.0f) && !lighting.setShadowBudget(100u) &&
                                     !lighting.setShadowBudget(1u << 27) && !lighting.setDirectionalShadowBudget(100u) &&
                                     lighting.getDirectionalShadowBudget() == 2048u * 1024u && lighting.setDirectionalShadowBudget(DIRECTIONAL_BUDGET) &&
                                     lighting.getReferenceSamples() == uint32_t(SAMPLES) && pointL.getSourceRadius() == L[1].radius;
                buildHeightField();
                if (horizon) {   // CPU 주 경로: 같은 배정(빛 차례 — 점 다음 스폿)
                    uint32_t used = 0, next = 0;
                    hor[0].assignDirectional(L[0], DIRECTIONAL_BUDGET, hf);
                    hor[0].build(hf, fragment);
                    ok = ok && hor[1].assign(L[1], used, budget(), hf, &next); used = next;
                    ok = ok && hor[2].assign(L[2], used, budget(), hf, &next);
                    hor[1].build(hf, fragment);
                    hor[2].build(hf, fragment);
                    ok = ok && lighting.setShadowBudget(SMALL_BUDGET);   // 프레임 1: 스폿이 자리를 못 받음
                }
                std::printf("[hl_shadow] rejects %d, mode %s\n", int(rejects), fragment ? "horizon_fragment" : horizon ? "horizon" : "reference");
                return ok && rejects;
            }

            void update(uint32_t frame) override {
                if (!horizon) { return; }
                if (frame == 2) {   // 프레임 1 의 갱신 결과
                    droppedSmall = lighting.shadowDroppedCount();
                    scaleSmall = lighting.shadowScale();
                    lighting.setShadowBudget(budget());
                }
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM || img.width != W || img.height != H) { std::printf("[hl_shadow] unexpected image\n"); return false; }
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                const Light* L = lights();
                const float rough = std::nearbyint(0.5f * 255) / 255, f0 = std::nearbyint(0.04f * 255) / 255;
                int checked = 0, over = 0, maxDiff = 0, wx = -1, wy = -1, shadowed = 0;
                for (uint32_t py = 1; py < H; py += STRIDE) {
                    for (uint32_t px = 1; px < W; px += STRIDE) {
                        const vec2 p(float(px) + 0.5f, float(py) + 0.5f);
                        if (nearEdge(p)) { continue; }
                        vec3 albedo, n;
                        float h;
                        surface(p, &albedo, &n, &h);
                        const vec3 pp(p.x, p.y, h);
                        vec3 c = mul(albedo, 0.1f);
                        bool any = false;
                        for (int k = 0; k < 3; ++k) {
                            vec3 s = shade(L[k], pp, n, albedo, rough, f0);
                            if (s.x > 0 || s.y > 0 || s.z > 0) {
                                float v;
                                if (horizon) {
                                    v = hor[k].visibility(pp);
                                    {   // 기준 판 대비 오차(로그)
                                        const float ref = referenceVisibility(hf, L[k], pp, SAMPLES, 1.0f);
                                        const float e = std::fabs(v - ref);
                                        errSum[k] += e; errMax[k] = yr::max(errMax[k], e); ++errCount[k];
                                        flips[k] += (v < 0.5f) != (ref < 0.5f);
                                        penHorizon[k] += v > 0.0f && v < 1.0f;
                                        penReference[k] += ref > 0.0f && ref < 1.0f;
                                    }
                                }
                                else { v = referenceVisibility(hf, L[k], pp, SAMPLES, 1.0f); }
                                if (v < 1.0f) { any = true; }
                                s = mul(s, v);
                            }
                            c = add(c, s);
                        }
                        if (any) { ++shadowed; }
                        const float want[4] = { c.x, c.y, c.z, 1.0f };
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        int diff = 0;
                        for (int k = 0; k < 4; ++k) { diff = yr::max(diff, std::abs(int(q[k]) - int(std::lround(yr::clamp(want[k], 0.0f, 1.0f) * 255.0f)))); }
                        ++checked;
                        if (diff > TOLERANCE) {
                            if (over < 6) { std::printf("[hl_shadow] (%u,%u) got %u %u %u, want %.1f %.1f %.1f\n", px, py, q[0], q[1], q[2], want[0] * 255, want[1] * 255, want[2] * 255); }
                            ++over;
                        }
                        if (diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                bool pass = checked > 0 && float(over) <= ALLOW_RATIO * float(checked) && shadowed >= MIN_SHADOWED;
                if (horizon) {
                    const char* names[3] = { "directional", "point", "spot" };
                    for (int k = 0; k < 3; ++k) {
                        std::printf("[hl_shadow] horizon vs reference %s: pixels %d, mean %.4f, max %.3f, flips %d (%.3f%%), penumbra px horizon %d / reference %d\n",
                                    names[k], errCount[k], errSum[k] / float(yr::max(errCount[k], 1)), errMax[k], flips[k],
                                    100.0f * float(flips[k]) / float(yr::max(errCount[k], 1)), penHorizon[k], penReference[k]);
                    }
                    std::printf("[hl_shadow] budget: small scale %.3f (want < 1) dropped %d (want 0), now scale %.3f dropped %u (want 1, 0)\n", double(scaleSmall),
                                droppedSmall, double(lighting.shadowScale()), lighting.shadowDroppedCount());
                    pass = pass && droppedSmall == 0 && scaleSmall < 1.0f && lighting.shadowDroppedCount() == 0 && lighting.shadowScale() == 1.0f;
                    if (wide) {
                        for (int k = 1; k < 3; ++k) {
                            const float ratio = float(flips[k]) / float(yr::max(errCount[k], 1));
                            std::printf("[hl_shadow] wide %s: %d rows x %d cells from %.1f, cell %.3f (want > 1024 cells, <= 0.5), flips %.3f%% (want <= %.1f%%)\n", names[k],
                                        int(hor[k].angles), int(hor[k].dists), double(hor[k].start), double(hor[k].dr), double(100.0f * ratio), double(100.0f * WIDE_FLIPS));
                            pass = pass && hor[k].dists > 1024.0f && hor[k].dr <= 0.5f && errCount[k] > 1000 && ratio <= WIDE_FLIPS;
                        }
                    }
                    const float ds = lighting.directionalShadowScale();
                    std::printf("[hl_shadow] directional grid: %d rows x %d cells, scale gpu %.4f cpu %.4f (want same within 1e-3, > 1)\n", int(hor[0].angles), int(hor[0].dists),
                                double(ds), double(hor[0].sigma));
                    pass = pass && std::fabs(ds - hor[0].sigma) < 1e-3f && ds > 1.0f && hor[0].dists > 1024.0f;
                }
                std::printf("[hl_shadow] f%u: checked %d, shadowed %d, over %d (%.3f%%, allow %.1f%%), max %d at (%d,%d)\n", frame, checked, shadowed, over,
                            100.0f * float(over) / float(yr::max(checked, 1)), 100.0f * ALLOW_RATIO, maxDiff, wx, wy);
                if (!simulated && !horizon) { simulate(); simulated = true; }
                return pass;
            }

        private:
            static constexpr uint32_t GROUND = 0xFF999999u, PILLAR = 0xFFD8D8D8u;
            static inline const vec2 PILLARS[4] = { vec2(200, 120), vec2(440, 110), vec2(380, 260), vec2(-40, 200) };

            const Light* lights() const {
                static const float dl = std::sqrt(1.25f);
                static const float c30 = std::cos(PI / 6.0f), s30 = std::sin(PI / 6.0f);
                static const Light L[3] = {
                    { 0, vec3(0, 0, 0), 0, vec3(c30 / dl, 0.5f * c30 / dl, -s30), vec3(0.35f, 0.35f, 0.35f), 1, 1, 0.03f },
                    { 1, vec3(320, 180, 80), 320, vec3(1, 0, 0), vec3(1.0f, 0.9f, 0.7f), 1, 1, 6.0f },
                    { 2, vec3(60, 330, 70), 400, vec3(0.70710678f, -0.70710678f, 0), vec3(0.6f, 0.7f, 1.0f), std::cos(0.4f), std::cos(0.9f), 4.0f },
                };
                static const Light distant[3] = {
                    L[0],
                    { 1, vec3(-1400, 100, 900), 3000, vec3(1, 0, 0), vec3(1.0f, 0.9f, 0.7f), 1, 1, 20.0f },
                    { 2, vec3(1900, 200, 900), 3500, vec3(-1, 0, 0), vec3(0.6f, 0.7f, 1.0f), std::cos(0.4f), std::cos(0.9f), 20.0f },
                };
                return wide ? distant : L;
            }
            uint32_t budget() const { return wide ? BUDGET * 2 : BUDGET; }
            static float rampHeight(int i) { return toHalf(std::nearbyint(255.0f * float(i) / 63.0f) / 255.0f * 30.0f); }

            /// G 버퍼 높이장(LIT 판이 쓰는 값을 해석으로): 바닥 0, 기둥 60, 벽 40, 경사 텍스처.
            void buildHeightField() {
                hf.reset(int(GW), int(GH), vec2(OX, OY));
                for (int y = 0; y < int(GH); ++y) {
                    for (int x = 0; x < int(GW); ++x) {
                        const float wxp = float(x) + 0.5f - OX, wyp = float(y) + 0.5f - OY;
                        float h = 0.0f;
                        for (const vec2& c : PILLARS) {
                            if (std::fabs(wxp - c.x) < 12.0f && std::fabs(wyp - c.y) < 12.0f) { h = 60.0f; }
                        }
                        if (wxp > 240 && wxp < 320 && wyp > 244 && wyp < 256) { h = 40.0f; }
                        if (wxp > 500 && wxp < 564 && wyp > 200 && wyp < 232) { h = rampHeight(int(std::floor(wxp - 500.0f))); }
                        hf.at(x, y) = h;
                    }
                }
            }

            bool nearEdge(const vec2& p) const {
                auto band = [&](float x0, float y0, float x1, float y1) {
                    const bool outer = p.x > x0 - 2 && p.x < x1 + 2 && p.y > y0 - 2 && p.y < y1 + 2;
                    const bool inner = p.x > x0 + 2 && p.x < x1 - 2 && p.y > y0 + 2 && p.y < y1 - 2;
                    return outer && !inner;
                };
                for (const vec2& c : PILLARS) { if (band(c.x - 12, c.y - 12, c.x + 12, c.y + 12)) { return true; } }
                return band(240, 244, 320, 256) || band(500, 200, 564, 232);
            }

            /// 픽셀의 알베도·법선(높이 기울기)·높이(lighting2d_main.glsl 과 같은 식).
            void surface(const vec2& p, vec3* albedo, vec3* n, float* h) const {
                const int gx = int(std::floor(p.x + OX)), gy = int(std::floor(p.y + OY));
                *h = hf.at(gx, gy);
                const bool pillar = *h >= 40.0f;
                const uint32_t c = pillar ? PILLAR : GROUND;
                const bool slope = p.x > 500 && p.x < 564 && p.y > 200 && p.y < 232;
                *albedo = slope ? vec3(1, 1, 1) : vec3((c & 255u) / 255.0f, ((c >> 8) & 255u) / 255.0f, ((c >> 16) & 255u) / 255.0f);
                auto at = [&](int x, int y) { return hf.at(yr::clamp(x, 0, int(GW) - 1), yr::clamp(y, 0, int(GH) - 1)); };
                const float dx = (at(gx + 1, gy) - at(gx - 1, gy)) * 0.5f, dy = (at(gx, gy + 1) - at(gx, gy - 1)) * 0.5f;
                *n = norm(vec3(-dx, -dy, 1.0f));
            }

            /// R16F 판단 모의(로그만).
            void simulate() const {
                const Light* L = lights();
                for (int k = 0; k < 3; ++k) {
                    Light hard = L[k];
                    hard.radius = 0.0f;
                    Polar polar32, polar16;
                    Sweep sweep32, sweep16;
                    if (k == 0) { sweep32.build(hf, hard.dir, false); sweep16.build(hf, hard.dir, true); }
                    else { polar32.build(hf, hard.pos, hard.range, false); polar16.build(hf, hard.pos, hard.range, true); }
                    int count = 0, flip32 = 0, flip16 = 0, diff = 0;
                    for (uint32_t py = 1; py < H; py += STRIDE) {
                        for (uint32_t px = 1; px < W; px += STRIDE) {
                            const vec2 p(float(px) + 0.5f, float(py) + 0.5f);
                            if (nearEdge(p)) { continue; }
                            vec3 albedo, n;
                            float h;
                            surface(p, &albedo, &n, &h);
                            const vec3 pp(p.x, p.y, h);
                            const vec3 s = shade(hard, pp, n, albedo, 0.5f, 0.04f);
                            if (!(s.x > 0 || s.y > 0 || s.z > 0)) { continue; }
                            const float ref = referenceVisibility(hf, hard, pp, 1, 1.0f);
                            const float v32 = k == 0 ? sweep32.visibility(pp) : polar32.visibility(pp);
                            const float v16 = k == 0 ? sweep16.visibility(pp) : polar16.visibility(pp);
                            ++count;
                            flip32 += v32 != ref;
                            flip16 += v16 != ref;
                            diff += v16 != v32;
                        }
                    }
                    const char* names[3] = { "directional(sweep)", "point(polar)", "spot(polar)" };
                    std::printf("[hl_shadow] R16F sim %s: pixels %d, flips vs reference fp32 %d (%.3f%%) fp16 %d (%.3f%%), fp16!=fp32 %d (%.3f%%)\n", names[k], count,
                                flip32, 100.0f * float(flip32) / float(yr::max(count, 1)), flip16, 100.0f * float(flip16) / float(yr::max(count, 1)), diff,
                                100.0f * float(diff) / float(yr::max(count, 1)));
                }
            }

            static constexpr uint32_t BUDGET = 2048u * 1024u, SMALL_BUDGET = 700000u, DIRECTIONAL_BUDGET = 1024u * 1024u;
            static constexpr float WIDE_FLIPS = 0.01f;
            UniquePtr<PassGraph> gbufferNode;
            HeightField hf;
            bool horizon = false;
            bool fragment = false;   // 판 hl_shadow_horizon_fragment(Horizon2DPath::FRAGMENT)
            bool wide = false;       // 판 *_wide(먼 광원)
            Horizon hor[3];
            int droppedSmall = -1;
            float scaleSmall = 1.0f;
            float errSum[3] = {}, errMax[3] = {};
            int errCount[3] = {}, flips[3] = {}, penHorizon[3] = {}, penReference[3] = {};
            bool simulated = false;
            SpritePipeline pipe;
            Sampler nearest;
            Texture rampTex;
            ShapeMaterial groundMat, pillarMat;
            PolylineMaterial wallMat;
            SpriteMaterial slopeMat;
            ShapeRenderer groundR, pillarR;
            PolylineRenderer wallR;
            SpriteBatch slopeBatch;
            RenderItem2D<> slopeItem;
            Transform2D<Affine::TRANSLATE> pointTf;
            Transform2D<Affine::TRANSLATE_ROTATE> spotTf;
            Transform2D<Affine::ROTATE> dirTf;
            SceneLight2D<> dirL, pointL, spotL;
            Scene2D<> scene;
            View2D view;
            Lighting2D lighting;
        };
    }

    GpuTestBlock* createHlShadowBlock() { return new HlShadowBlock(); }
}
#endif // YR_LIGHT2D
