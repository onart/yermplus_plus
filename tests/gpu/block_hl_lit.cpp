// hl_lit 블록(spec-32 HLa): 2D 빌트인의 LIT 판이 쓴 G 버퍼(화면 + 사방 12.5% 띠, 800×450)를 Lighting2D 가 읽어 화면(640×360)에 그림자 없는
// 조명(확산 Lambert·GGX 정반사·환경광)을 씁니다. 같은 식의 CPU 기준(반정밀도·8비트 양자화까지 따라 함)과 픽셀마다 견줍니다. 카메라는 항등
// (월드 = 화면 픽셀), 객체는 겹치지 않습니다.
//   A   스프라이트 (40,40)–(104,104), 기운 법선 텍스처(텍스처 +x 쪽 30°) — 법선 그대로
//   A2  같은 것을 π/2 돌림(가운데 (200,72)) — 법선이 화면 +y 쪽
//   A3  같은 것을 x 뒤집음(크기 x 음수, 가운데 (296,72)) — 법선이 −x 쪽
//   B   스프라이트 (360,40)–(392,72), 높이 텍스처(R = x 경사 0~40, 법선 텍스처 없음) — 조명 패스가 높이 기울기로 법선을 유도
//   C   9-slice (420,40)–(500,100), 바닥 높이 10
//   D   타일맵 (520,40) 칸 넷(16 px, 타일 둘), 뒤집기 0·X·Y|D·D, 법선 아틀라스는 A 와 같은 기운 법선 — 칸마다 뒤집기를 따라 법선이 돎
//   E   SDF 사각형 (40,160)–(140,220) 높이 25, F 다각형 (180,160)–(260,220) 높이 5, G 폴리라인 (300,190)–(420,190) 폭 20 높이 15
// 빛: 방향광(+x 로 나아감, 고도각 45°, 0.4), 점광 (360,120) 높이 50 범위 260, 스폿 (100,330) 높이 40 범위 320 위(−y)로 반각 0.35·0.7,
// 환경광 0.1. 배경은 G 버퍼 알베도 지움 값 (0.2,0.3,0.4,0) 그대로 나와야 합니다.
// 검사: 객체 상자 가장자리 2 px 안은 빼고 성분 차 TOLERANCE 까지. setup 에서 거절 길(LIT + 마스크, setLit ↔ 그라디언트, 잘못된 띠·고도각,
// 겹친 광원 등록)과 빛 수(lightCount 3)를 봅니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_transform.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/scene/yr_sprite.h"
#include "../../src/scene/yr_shape2d.h"
#include "../../src/scene/yr_nine_slice.h"
#include "../../src/scene/yr_tile_map.h"
#include "../../src/scene/yr_light2d.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>

namespace yr {
    namespace {
        constexpr float PI = 3.14159265f;

        /// float → 반정밀도 → float(가장 가까운 짝수로).
        float toHalf(float f) {
            if (f == 0.0f || !std::isfinite(f)) { return f; }
            int e;
            std::frexp(std::fabs(f), &e);
            const float step = std::ldexp(1.0f, yr::max(e, -13) - 11);
            return std::copysign(std::nearbyint(std::fabs(f) / step) * step, f);
        }
        float u8(float v) { return std::nearbyint(yr::clamp(v, 0.0f, 1.0f) * 255.0f) / 255.0f; }

        /// 지역 → 월드 선형 a(열 a0·a1)의 역전치(lit2d_vert.glsl 의 yrLit2DFrame).
        vec4 frameOf(vec2 a0, vec2 a1) {
            const float det = a0.x * a1.y - a1.x * a0.y;
            const float s = det < 0.0f ? -1.0f : 1.0f;
            return vec4(s * a1.y, -s * a1.x, -s * a0.y, s * a0.x);
        }
        /// lit2d.glsl 의 yrLit2DNormal + yrLit2DWrite 의 정규화 → 저장되는 법선 xy(반정밀도).
        vec2 storedNormal(const uint8_t rgb[3], const vec4& frame) {
            const float tx = rgb[0] / 255.0f * 2 - 1, ty = rgb[1] / 255.0f * 2 - 1, tz = rgb[2] / 255.0f * 2 - 1;
            const float lx = tx, ly = -ty;
            const float wx = frame.x * lx + frame.z * ly, wy = frame.y * lx + frame.w * ly;
            const float lw = std::sqrt(wx * wx + wy * wy), ll = std::sqrt(lx * lx + ly * ly);
            const float xy0 = lw > 1e-6f ? wx / lw * ll : 0.0f, xy1 = lw > 1e-6f ? wy / lw * ll : 0.0f;
            const float z = yr::max(tz, 0.0f);
            const float len = std::sqrt(xy0 * xy0 + xy1 * xy1 + z * z);
            return vec2(toHalf(xy0 / len), toHalf(xy1 / len));
        }

        struct Light2DRef { int type; vec3 pos; float range; vec3 dir; vec3 color; float cosIn, cosOut; };

        /// lighting2d_main.glsl 의 yrShade2D.
        vec3 shade(const Light2DRef& L, const vec3& p, const vec3& n, const vec3& albedo, float roughness, float f0) {
            vec3 radiance = L.color;
            vec3 l;
            if (L.type == 0) { l = vec3(-L.dir.x, -L.dir.y, -L.dir.z); }
            else {
                const vec3 t(L.pos.x - p.x, L.pos.y - p.y, L.pos.z - p.z);
                const float dxy = std::sqrt(t.x * t.x + t.y * t.y);
                if (dxy >= L.range) { return vec3(0, 0, 0); }
                const float q = dxy / L.range, q2 = q * q;
                const float w = yr::clamp(1.0f - q2 * q2, 0.0f, 1.0f);
                radiance = radiance * (w * w);
                if (L.type == 2) {
                    const float cd = dxy > 1e-4f ? (-t.x / dxy) * L.dir.x + (-t.y / dxy) * L.dir.y : 1.0f;
                    const float s = yr::clamp((cd - L.cosOut) / yr::max(L.cosIn - L.cosOut, 1e-4f), 0.0f, 1.0f);
                    radiance = radiance * (s * s);
                }
                const float tl = yr::max(std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z), 1e-6f);
                l = vec3(t.x / tl, t.y / tl, t.z / tl);
            }
            const float nl = n.x * l.x + n.y * l.y + n.z * l.z;
            if (nl <= 0.0f) { return vec3(0, 0, 0); }
            const float nv = yr::max(n.z, 1e-4f);
            const float r = yr::max(roughness, 0.04f), a = r * r, a2 = a * a, k = (r + 1) * (r + 1) / 8;
            vec3 h(l.x, l.y, l.z + 1.0f);
            const float hl = std::sqrt(h.x * h.x + h.y * h.y + h.z * h.z);
            h = vec3(h.x / hl, h.y / hl, h.z / hl);
            const float nh = yr::max(n.x * h.x + n.y * h.y + n.z * h.z, 0.0f), vh = yr::max(h.z, 0.0f);
            const float dd = nh * nh * (a2 - 1) + 1;
            const float D = a2 / (PI * dd * dd);
            const float G = (nv / (nv * (1 - k) + k)) * (nl / (nl * (1 - k) + k));
            const float F = f0 + (1 - f0) * std::pow(1 - vh, 5.0f);
            const float spec = D * G * F / (4 * nv * nl);
            return vec3(((1 - F) * albedo.x + PI * spec) * radiance.x * nl, ((1 - F) * albedo.y + PI * spec) * radiance.y * nl,
                        ((1 - F) * albedo.z + PI * spec) * radiance.z * nl);
        }

        class HlLitBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 3;
            static constexpr uint32_t W = 640, H = 360;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                return po;
            }

            ~HlLitBlock() override {
                if (gbufferNode) { view.removeTarget(gbufferNode.get()); }
                lighting.clearTarget();
            }

            bool setup(PassGraph& node) override {
                if (node.getPass().width() != W || node.getPass().height() != H) { std::printf("[hl_lit] size must be 640x360\n"); return false; }
                if (!pipe.create()) { std::printf("[hl_lit] pipeline\n"); return false; }
                if (!makeTextures()) { std::printf("[hl_lit] textures\n"); return false; }

                // G 버퍼 노드: 화면 + 사방 round(화면 × 0.125).
                gw = W + 2 * uint32_t(std::lround(W * 0.125)); gh = H + 2 * uint32_t(std::lround(H * 0.125));
                RenderPassCreationOptions go;
                go.width = gw;
                go.height = gh;
                go.color[0].format = TextureFormat::RGBA8_UNORM;
                go.color[0].clear[0] = 0.2f; go.color[0].clear[1] = 0.3f; go.color[0].clear[2] = 0.4f; go.color[0].clear[3] = 0.0f;
                go.color[0].sampledAfter = true;
                go.color[1].format = TextureFormat::RGBA16_FLOAT;
                go.color[1].sampledAfter = true;
                go.color[2].format = TextureFormat::RG8_UNORM;
                go.color[2].sampledAfter = true;
                RenderPass gp = Graphics::createRenderPass(go);
                if (!gp) { std::printf("[hl_lit] gbuffer pass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                gbufferNode = makeUnique<PassGraph>(gp);

                bool ok = true;
                // A·A2·A3: 기운 법선, 알베도 단색.
                const vec2 aPos[3] = { vec2(40, 40), vec2(200, 72), vec2(296, 72) };
                const vec2 aSize[3] = { vec2(64, 64), vec2(64, 64), vec2(-64, 64) };
                const vec2 aPivot[3] = { vec2(0, 0), vec2(0.5f, 0.5f), vec2(0.5f, 0.5f) };
                const float aAngle[3] = { 0.0f, PI * 0.5f, 0.0f };
                ok = ok && matA.create(pipe, SpriteMode::LIT) && matA.setTexture(&albedoTex, &nearest) && matA.setLightTextures(&tiltTex, nullptr, nullptr);
                for (uint32_t i = 0; i < 3 && ok; ++i) {
                    Sprite s;
                    s.position = aPos[i]; s.size = aSize[i]; s.pivot = aPivot[i]; s.angle = aAngle[i];
                    ok = spriteBatch[i].update(&s, 1);
                    spriteBatch[i].apply(&spriteItem[i]);
                    spriteItem[i].setMaterial(&matA);
                }
                // B: 높이 텍스처만.
                ok = ok && matB.create(pipe, SpriteMode::LIT) && matB.setTexture(&albedoTex, &nearest) && matB.setLightTextures(nullptr, &rampTex, nullptr) &&
                     matB.setHeight(0.0f, 40.0f);
                if (ok) {
                    Sprite s;
                    s.position = vec2(360, 40); s.size = vec2(32, 32);
                    ok = spriteBatch[3].update(&s, 1);
                    spriteBatch[3].apply(&spriteItem[3]);
                    spriteItem[3].setMaterial(&matB);
                }
                // C: 9-slice.
                ok = ok && matC.create(pipe, SpriteMode::LIT) && matC.setTexture(&albedoTex, &nearest) && matC.setHeight(10.0f);
                NineSlice ns;
                ns.position = vec2(420, 40); ns.size = vec2(80, 60); ns.border = vec4(8, 8, 8, 8); ns.innerUv = vec4(0.25f, 0.25f, 0.75f, 0.75f);
                ok = ok && nineR.setSlices(&ns, 1);
                nineR.item.setMaterial(&matC);
                // D: 타일맵.
                ok = ok && tileSet.setGrid(32, 16, 16, 16, 0, 0, 2) && tiles.map.setCellSize(vec2(16, 16)) && tiles.map.setOrigin(vec2(520, 40)) &&
                     tiles.map.addLayer(4, 1, &tileSet) == 0;
                for (uint32_t x = 0; x < 4 && ok; ++x) {
                    TileCell c;
                    c.tile = uint16_t(1 + (x & 1));
                    c.flags = TILE_FLAGS[x];
                    ok = tiles.map.layer(0).setTile(x, 0, c);
                }
                ok = ok && tiles.build(pipe, SpriteMode::LIT) && tiles.material(0)->setTexture(&atlasTex, &nearest) &&
                     tiles.material(0)->setLightTextures(&tiltAtlasTex, nullptr, nullptr);
                // E·F·G: 도형(높이만).
                ok = ok && matE.create(pipe) && matE.setLit(true) && matE.setHeight(25.0f) && matF.create(pipe) && matF.setLit(true) && matF.setHeight(5.0f) &&
                     matG.create(pipe) && matG.setLit(true) && matG.setHeight(15.0f);
                const SdfShape e = SdfShape::rect(vec2(90, 190), vec2(50, 30), E_COLOR);
                const vec2 quad[4] = { vec2(180, 160), vec2(260, 160), vec2(260, 220), vec2(180, 220) };
                Polygon pg;
                pg.points = quad; pg.count = 4; pg.color = F_COLOR;
                const vec2 line[2] = { vec2(300, 190), vec2(420, 190) };
                Polyline pl;
                pl.points = line; pl.count = 2; pl.width = 20.0f; pl.color = G_COLOR; pl.cap = LineCap::BUTT;
                ok = ok && rE.setShapes(&e, 1) && rF.setPolygons(&pg, 1) && rG.setLines(&pl, 1);
                rE.item.setMaterial(&matE); rF.item.setMaterial(&matF); rG.item.setMaterial(&matG);
                if (!ok) { std::printf("[hl_lit] objects\n"); return false; }

                // 빛.
                ok = dirL.setType(LightType::DIRECTIONAL) && dirL.setColor(vec3(0.4f, 0.4f, 0.4f)) && dirL.setElevation(PI * 0.25f) &&
                     pointL.setType(LightType::POINT) && pointL.setColor(vec3(1.0f, 0.9f, 0.7f)) && pointL.setHeight(50.0f) && pointL.setRange(260.0f) &&
                     spotL.setType(LightType::SPOT) && spotL.setColor(vec3(0.6f, 0.7f, 1.0f)) && spotL.setHeight(40.0f) && spotL.setRange(320.0f) &&
                     spotL.setSpotAngles(0.35f, 0.7f);
                pointTf.setLocalPosition(vec2(360, 120));
                pointL.source.attachTo(&pointTf);
                spotTf.setLocalPosition(vec2(100, 330));
                spotTf.setLocalRotation(complex(0.0f, -1.0f));   // +x → −y(화면 위)
                spotL.source.attachTo(&spotTf);
                if (!ok) { std::printf("[hl_lit] lights\n"); return false; }

                RenderItem2DBase* items[9] = { &spriteItem[0], &spriteItem[1], &spriteItem[2], &spriteItem[3], &nineR.item, &tiles.items()[0], &rE.item, &rF.item, &rG.item };
                for (RenderItem2DBase* it : items) { ok = ok && scene.add(static_cast<RenderItem2D<>*>(it)); }
                ok = ok && scene.addLight(&dirL) && scene.addLight(&pointL) && scene.addLight(&spotL);
                const ScenePass gk = pipe.gbuffer();
                ok = ok && view.addScene(&scene) && view.addTarget(gbufferNode.get(), 0, &gk, 1);
                ok = ok && lighting.create() && lighting.setAmbient(vec3(0.1f, 0.1f, 0.1f)) &&
                     lighting.setSources(gp.colorTarget(0), gp.colorTarget(1), gp.colorTarget(2)) && lighting.setTarget(&node, 0);
                lighting.setView(&view);
                node.setPredecessor(1, gbufferNode.get());
                if (!ok) { std::printf("[hl_lit] wiring\n"); return false; }

                // 거절 길.
                bool rejects = !scene.addLight(&pointL) && !view.setHeightMargin(-1.0f) && view.getHeightMargin() == 0.125f && !dirL.setElevation(0.0f) &&
                               !lighting.setAmbient(vec3(-1, 0, 0));
                Mask2D mk = Mask2D::fromRect(&albedoTex, nullptr, AABB2D(vec2(0, 0), vec2(10, 10)));
                SpriteMaterial litMask;
                rejects = rejects && litMask.create(pipe, SpriteMode::LIT) && !litMask.setMask(&mk) && litMask.getMask() == nullptr;
                SpriteMaterial maskLit;
                rejects = rejects && maskLit.create(pipe, SpriteMode::BLENDED) && maskLit.setMask(&mk) && !maskLit.create(pipe, SpriteMode::LIT) &&
                          maskLit.getMode() == SpriteMode::BLENDED;
                Gradient2D g;
                g.a = vec2(0, 0); g.b = vec2(10, 0);
                ShapeMaterial gs;
                rejects = rejects && gs.create(pipe) && gs.setGradient(&g) && !gs.setLit(true) && !gs.isLit() && gs.setGradient(nullptr) && gs.setLit(true) &&
                          !gs.setGradient(&g) && gs.isLit() && !matE.setSpecular(1.5f, 0.0f);
                std::printf("[hl_lit] rejects %d, gbuffer %ux%u\n", int(rejects), gw, gh);
                return rejects;
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM || img.width != W || img.height != H) { std::printf("[hl_lit] unexpected image\n"); return false; }
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                const Light2DRef lights[3] = {
                    { 0, vec3(0, 0, 0), 0, vec3(std::cos(PI * 0.25f), 0, -std::sin(PI * 0.25f)), vec3(0.4f, 0.4f, 0.4f), 1, 1 },
                    { 1, vec3(360, 120, 50), 260, vec3(1, 0, 0), vec3(1.0f, 0.9f, 0.7f), 1, 1 },
                    { 2, vec3(100, 330, 40), 320, vec3(0, -1, 0), vec3(0.6f, 0.7f, 1.0f), std::cos(0.35f), std::cos(0.7f) },
                };
                const float rough = u8(0.5f), f0 = u8(0.04f);
                int checked = 0, skipped = 0, over = 0, maxDiff = 0, wx = -1, wy = -1, per[10] = {};
                for (uint32_t py = 0; py < H; ++py) {
                    for (uint32_t px = 0; px < W; ++px) {
                        const vec2 p(float(px) + 0.5f, float(py) + 0.5f);
                        int which = -1;
                        bool edge = false;
                        for (int k = 0; k < 9; ++k) {
                            const Box& b = BOXES[k];
                            if (p.x > b.x0 - 2 && p.x < b.x1 + 2 && p.y > b.y0 - 2 && p.y < b.y1 + 2) {
                                if (p.x > b.x0 + 2 && p.x < b.x1 - 2 && p.y > b.y0 + 2 && p.y < b.y1 - 2) { which = k; } else { edge = true; }
                            }
                        }
                        if (edge) { ++skipped; continue; }
                        float want[4] = { u8(0.2f), u8(0.3f), u8(0.4f), 0.0f };
                        if (which >= 0) {
                            vec3 albedo;
                            vec3 n(0, 0, 1);
                            float h = 0.0f;
                            surface(which, p, &albedo, &n, &h);
                            vec3 c(albedo.x * 0.1f, albedo.y * 0.1f, albedo.z * 0.1f);
                            for (const Light2DRef& L : lights) {
                                const vec3 s = shade(L, vec3(p.x, p.y, h), n, albedo, rough, f0);
                                c = vec3(c.x + s.x, c.y + s.y, c.z + s.z);
                            }
                            want[0] = c.x; want[1] = c.y; want[2] = c.z; want[3] = 1.0f;
                            ++per[which];
                        }
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        int diff = 0;
                        for (int k = 0; k < 4; ++k) { diff = yr::max(diff, std::abs(int(q[k]) - int(std::lround(yr::clamp(want[k], 0.0f, 1.0f) * 255.0f)))); }
                        ++checked;
                        if (diff > TOLERANCE) {
                            if (over < 8) { std::printf("[hl_lit] (%u,%u) obj %d got %u %u %u %u, want %.1f %.1f %.1f %.1f\n", px, py, which, q[0], q[1], q[2], q[3],
                                                        want[0] * 255, want[1] * 255, want[2] * 255, want[3] * 255); }
                            ++over;
                        }
                        if (diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                const bool stats = lighting.lightCount() == 3 && lighting.droppedLightCount() == 0;
                std::printf("[hl_lit] f%u: checked %d (A %d A2 %d A3 %d B %d C %d D %d E %d F %d G %d), skipped %d, over %d, max %d at (%d,%d), lights %u\n", frame,
                            checked, per[0], per[1], per[2], per[3], per[4], per[5], per[6], per[7], per[8], skipped, over, maxDiff, wx, wy, lighting.lightCount());
                bool all = stats && over == 0;
                for (int k = 0; k < 9; ++k) { all = all && per[k] > 0; }
                return all;
            }

        private:
            struct Box { float x0, y0, x1, y1; };
            static constexpr Box BOXES[9] = {
                { 40, 40, 104, 104 }, { 168, 40, 232, 104 }, { 264, 40, 328, 104 }, { 360, 40, 392, 72 }, { 420, 40, 500, 100 },
                { 520, 40, 584, 56 }, { 40, 160, 140, 220 }, { 180, 160, 260, 220 }, { 300, 180, 420, 200 } };
            static constexpr uint8_t TILE_FLAGS[4] = { 0, TILE_FLIP_X, TILE_FLIP_Y | TILE_FLIP_D, TILE_FLIP_D };
            static constexpr uint32_t E_COLOR = 0xFF204CE6u, F_COLOR = 0xFF40C030u, G_COLOR = 0xFFE06040u;
            static constexpr uint8_t ALBEDO[3] = { 204, 204, 204 };
            static constexpr uint8_t TILT[3] = { 191, 128, 238 };
            static constexpr uint8_t TILE_RGB[2][3] = { { 200, 60, 60 }, { 60, 200, 60 } };

            static vec3 rgbOf(uint32_t c) { return vec3((c & 255u) / 255.0f, ((c >> 8) & 255u) / 255.0f, ((c >> 16) & 255u) / 255.0f); }
            static float rampHeight(int i) { return toHalf(std::nearbyint(255.0f * float(i) / 31.0f) / 255.0f * 40.0f); }

            /// 객체 k 의 픽셀 p 에서 G 버퍼 값을 거쳐 조명 패스가 쓰는 알베도·법선·높이(셰이더와 같은 양자화).
            void surface(int k, const vec2& p, vec3* albedo, vec3* n, float* h) const {
                const vec3 grey(ALBEDO[0] / 255.0f, ALBEDO[1] / 255.0f, ALBEDO[2] / 255.0f);
                auto fromStored = [](vec2 xy) { return vec3(xy.x, xy.y, std::sqrt(yr::max(1.0f - xy.x * xy.x - xy.y * xy.y, 0.0f))); };
                auto flat = [](float hh) { (void)hh; return vec3(0, 0, 1); };
                switch (k) {
                case 0: *albedo = grey; *n = fromStored(storedNormal(TILT, frameOf(vec2(1, 0), vec2(0, 1)))); *h = 0; break;
                case 1: {
                    const float c = std::cos(PI * 0.5f), s = std::sin(PI * 0.5f);
                    *albedo = grey; *n = fromStored(storedNormal(TILT, frameOf(vec2(c, s), vec2(-s, c)))); *h = 0; break;
                }
                case 2: *albedo = grey; *n = fromStored(storedNormal(TILT, frameOf(vec2(-1, 0), vec2(0, 1)))); *h = 0; break;
                case 3: {
                    const int i = int(std::floor(p.x - 360.0f));
                    *albedo = grey;
                    *h = rampHeight(i);
                    const float dx = (rampHeight(i + 1) - rampHeight(i - 1)) * 0.5f;
                    const float len = std::sqrt(dx * dx + 1.0f);
                    *n = vec3(-dx / len, 0.0f, 1.0f / len);
                    break;
                }
                case 4: *albedo = grey; *n = flat(10); *h = 10; break;
                case 5: {
                    const int cell = int(std::floor((p.x - 520.0f) / 16.0f));
                    const uint8_t f = TILE_FLAGS[cell];
                    const uint8_t* t = TILE_RGB[cell & 1];
                    *albedo = vec3(t[0] / 255.0f, t[1] / 255.0f, t[2] / 255.0f);
                    // tile_vert_main.glsl: f = D ? 맞바꿈 : I, Y 면 y 행 부호, X 면 x 행 부호(열 a0·a1).
                    vec2 a0 = (f & TILE_FLIP_D) ? vec2(0, 1) : vec2(1, 0), a1 = (f & TILE_FLIP_D) ? vec2(1, 0) : vec2(0, 1);
                    if (f & TILE_FLIP_Y) { a0.y = -a0.y; a1.y = -a1.y; }
                    if (f & TILE_FLIP_X) { a0.x = -a0.x; a1.x = -a1.x; }
                    *n = fromStored(storedNormal(TILT, frameOf(a0, a1)));
                    *h = 0;
                    break;
                }
                case 6: *albedo = rgbOf(E_COLOR); *h = 25; break;
                case 7: *albedo = rgbOf(F_COLOR); *h = 5; break;
                default: *albedo = rgbOf(G_COLOR); *h = 15; break;
                }
            }

            bool makeTextures() {
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                uint8_t solid[4 * 4 * 4], tilt[4 * 4 * 4], ramp[32 * 4 * 4], atlas[32 * 16 * 4], tiltAtlas[32 * 16 * 4];
                for (uint32_t i = 0; i < 16; ++i) {
                    for (uint32_t c = 0; c < 3; ++c) { solid[i * 4 + c] = ALBEDO[c]; tilt[i * 4 + c] = TILT[c]; }
                    solid[i * 4 + 3] = tilt[i * 4 + 3] = 255;
                }
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 32; ++x) {
                        uint8_t* q = ramp + (y * 32 + x) * 4;
                        q[0] = uint8_t(std::lround(255.0f * float(x) / 31.0f)); q[1] = q[2] = 0; q[3] = 255;
                    }
                }
                for (uint32_t y = 0; y < 16; ++y) {
                    for (uint32_t x = 0; x < 32; ++x) {
                        uint8_t* a = atlas + (y * 32 + x) * 4;
                        uint8_t* t = tiltAtlas + (y * 32 + x) * 4;
                        for (uint32_t c = 0; c < 3; ++c) { a[c] = TILE_RGB[x / 16][c]; t[c] = TILT[c]; }
                        a[3] = t[3] = 255;
                    }
                }
                TextureCreationOptions to;
                to.format = TextureFormat::RGBA8_UNORM;
                to.width = 4; to.height = 4;
                to.data = solid; albedoTex = Graphics::createTexture(to);
                to.data = tilt; tiltTex = Graphics::createTexture(to);
                to.width = 32; to.height = 4;
                to.data = ramp; rampTex = Graphics::createTexture(to);
                to.width = 32; to.height = 16;
                to.data = atlas; atlasTex = Graphics::createTexture(to);
                to.data = tiltAtlas; tiltAtlasTex = Graphics::createTexture(to);
                return nearest && albedoTex && tiltTex && rampTex && atlasTex && tiltAtlasTex;
            }

            UniquePtr<PassGraph> gbufferNode;
            uint32_t gw = 0, gh = 0;
            SpritePipeline pipe;
            Sampler nearest;
            Texture albedoTex, tiltTex, rampTex, atlasTex, tiltAtlasTex;
            SpriteMaterial matA, matB;
            NineSliceMaterial matC;
            ShapeMaterial matE;
            PolygonMaterial matF;
            PolylineMaterial matG;
            SpriteBatch spriteBatch[4];
            RenderItem2D<> spriteItem[4];
            NineSliceRenderer nineR;
            TileSet tileSet;
            TileMapRenderer tiles;
            ShapeRenderer rE;
            PolygonRenderer rF;
            PolylineRenderer rG;
            Transform2D<Affine::TRANSLATE> pointTf;
            Transform2D<Affine::TRANSLATE_ROTATE> spotTf;
            SceneLight2D<> dirL, pointL, spotL;
            Scene2D<> scene;
            View2D view;
            Lighting2D lighting;
        };
    }

    GpuTestBlock* createHlLitBlock() { return new HlLitBlock(); }
}
