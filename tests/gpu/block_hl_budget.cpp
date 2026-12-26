// hl_budget 블록(spec-32 HLe): 그림자 예산 배분(detail::ShadowAtlas2D::allocate) — 예산보다 많은 점광 12 개를 HORIZON(compute 길 기본)으로 그립니다.
// 카메라 항등, G 버퍼 800×450(화면 원점 (80,45)), 바닥(높이 0) 위 기둥 넷(높이 50). 점광은 3 × 4 격자, 세기·범위·높이가 빛마다 다름, 크기 3.
//   프레임 1  예산 BUDGET_SMALL(최소로도 넘침) — 몇이 꺼짐
//   프레임 2  예산 BUDGET(배율만 낮춤) — 끈 빛 0, 배율 < 1
// 검사: 프레임마다 shadowScale·shadowDroppedCount 가 같은 입력(블록이 Lighting2D 와 같은 식으로 센 원 해상도·중요도)의 allocate 와 같은가,
// 프레임 2 그림이 같은 배정의 CPU 주 경로(hl_shadow_cpu.h Horizon::assignFixed)와 4 픽셀마다 성분 차 3 까지(넘는 픽셀 0.5% 까지)인가.
#if defined(YR_LIGHT2D)   // YERM_LIGHT2D 를 끄면 블록이 없음
#include "yr_gputest.h"
#include "hl_shadow_cpu.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_transform.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/scene/yr_shape2d.h"
#include "../../src/scene/yr_light2d.h"

#include <cmath>
#include <cstdio>

namespace yr {
    namespace {
        using namespace hlshadow;

        class HlBudgetBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 3;
            static constexpr float ALLOW_RATIO = 0.005f;
            static constexpr int STRIDE = 4;
            static constexpr uint32_t W = 640, H = 360, GW = 800, GH = 450, LIGHTS = 12;
            static constexpr float OX = 80, OY = 45;
            static constexpr uint32_t BUDGET = 1u << 20, BUDGET_SMALL = 16000;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                return po;
            }

            ~HlBudgetBlock() override {
                if (gbufferNode) { view.removeTarget(gbufferNode.get()); }
                lighting.clearTarget();
            }

            bool setup(PassGraph& node) override {
                if (node.getPass().width() != W || node.getPass().height() != H) { std::printf("[hl_budget] size must be 640x360\n"); return false; }
                if (!pipe.create()) { std::printf("[hl_budget] pipeline\n"); return false; }
                RenderPassCreationOptions go;
                go.width = GW; go.height = GH;
                go.color[0].format = TextureFormat::RGBA8_UNORM;
                go.color[0].sampledAfter = true;
                go.color[1].format = TextureFormat::RGBA16_FLOAT;
                go.color[1].sampledAfter = true;
                go.color[2].format = TextureFormat::RG8_UNORM;
                go.color[2].sampledAfter = true;
                RenderPass gp = Graphics::createRenderPass(go);
                if (!gp) { std::printf("[hl_budget] gbuffer pass\n"); return false; }
                gbufferNode = makeUnique<PassGraph>(gp);

                bool ok = groundMat.create(pipe) && groundMat.setLit(true) && pillarMat.create(pipe) && pillarMat.setLit(true) && pillarMat.setHeight(50.0f);
                const SdfShape ground = SdfShape::rect(vec2(320, 180), vec2(400, 225), GROUND);
                SdfShape pillars[4];
                for (int i = 0; i < 4; ++i) { pillars[i] = SdfShape::rect(PILLARS[i], vec2(10, 10), PILLAR); }
                ok = ok && groundR.setShapes(&ground, 1) && pillarR.setShapes(pillars, 4);
                groundR.item.setMaterial(&groundMat);
                groundR.item.setSortPriority(-1);
                pillarR.item.setMaterial(&pillarMat);
                ok = ok && scene.add(&groundR.item) && scene.add(&pillarR.item);
                for (uint32_t i = 0; i < LIGHTS && ok; ++i) {
                    const Light& L = lightAt(i);
                    ok = lights[i].setType(LightType::POINT) && lights[i].setColor(L.color) && lights[i].setHeight(L.pos.z) && lights[i].setRange(L.range) &&
                         lights[i].setSourceRadius(L.radius);
                    tf[i].setLocalPosition(vec2(L.pos.x, L.pos.y));
                    lights[i].source.attachTo(&tf[i]);
                    ok = ok && scene.addLight(&lights[i]);
                }
                const ScenePass gk = pipe.gbuffer();
                ok = ok && view.addScene(&scene) && view.addTarget(gbufferNode.get(), 0, &gk, 1) && lighting.setShadowMode(Shadow2DMode::HORIZON) &&
                     lighting.create() && lighting.setAmbient(vec3(0.1f, 0.1f, 0.1f)) &&
                     lighting.setSources(gp.colorTarget(0), gp.colorTarget(1), gp.colorTarget(2)) && lighting.setTarget(&node, 0) &&
                     lighting.setShadowBudget(BUDGET_SMALL);
                lighting.setView(&view);
                lighting.setGBufferNode(gbufferNode.get());
                const bool rejects = ok && !lighting.setShadowMinResolution(0, 32) && !lighting.setShadowMinResolution(64, 1) && lighting.setShadowMinResolution(64, 32);
                if (!ok) { std::printf("[hl_budget] setup\n"); return false; }
                buildHeightField();
                // 같은 식의 배분(블록 쪽): 원 해상도·중요도.
                for (uint32_t i = 0; i < LIGHTS; ++i) { requests[i] = requestOf(lightAt(i)); }
                expectedSmallScale = detail::ShadowAtlas2D::allocate(requests, LIGHTS, BUDGET_SMALL, 64, 32, small);
                expectedScale = detail::ShadowAtlas2D::allocate(requests, LIGHTS, BUDGET, 64, 32, big);
                uint32_t droppedS = 0;
                for (uint32_t i = 0; i < LIGHTS; ++i) { droppedS += small[i].angles == 0; }
                expectedSmallDropped = droppedS;
                for (uint32_t i = 0; i < LIGHTS; ++i) {
                    hor[i].assignFixed(lightAt(i), big[i].angles, big[i].dists);
                    if (big[i].angles) { hor[i].build(hf); }
                }
                std::printf("[hl_budget] rejects %d, expected small: scale %.4f dropped %u, big: scale %.4f\n", int(rejects), double(expectedSmallScale),
                            expectedSmallDropped, double(expectedScale));
                return rejects && expectedSmallDropped > 0 && expectedScale < 1.0f;
            }

            void update(uint32_t frame) override {
                if (frame == 2) {   // 프레임 1 의 갱신 결과
                    gotSmallScale = lighting.shadowScale();
                    gotSmallDropped = lighting.shadowDroppedCount();
                    lighting.setShadowBudget(BUDGET);
                }
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM || img.width != W || img.height != H) { std::printf("[hl_budget] unexpected image\n"); return false; }
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                const float rough = std::nearbyint(0.5f * 255) / 255, f0 = std::nearbyint(0.04f * 255) / 255;
                int checked = 0, over = 0, maxDiff = 0, wx = -1, wy = -1, shadowed = 0;
                for (uint32_t py = 1; py < H; py += STRIDE) {
                    for (uint32_t px = 1; px < W; px += STRIDE) {
                        const vec2 p(float(px) + 0.5f, float(py) + 0.5f);
                        if (nearEdge(p)) { continue; }
                        const int gx = int(std::floor(p.x + OX)), gy = int(std::floor(p.y + OY));
                        const float hgt = hf.at(gx, gy);
                        const uint32_t col = hgt > 0.0f ? PILLAR : GROUND;
                        const vec3 albedo((col & 255u) / 255.0f, ((col >> 8) & 255u) / 255.0f, ((col >> 16) & 255u) / 255.0f);
                        const vec3 pp(p.x, p.y, hgt);
                        vec3 c = mul(albedo, 0.1f);
                        for (uint32_t k = 0; k < LIGHTS; ++k) {
                            vec3 s = shade(lightAt(k), pp, vec3(0, 0, 1), albedo, rough, f0);
                            if (s.x > 0 || s.y > 0 || s.z > 0) {
                                const float v = hor[k].visibility(pp);
                                if (v < 1.0f) { ++shadowed; }
                                s = mul(s, v);
                            }
                            c = add(c, s);
                        }
                        const float want[4] = { c.x, c.y, c.z, 1.0f };
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        int diff = 0;
                        for (int k = 0; k < 4; ++k) { diff = yr::max(diff, std::abs(int(q[k]) - int(std::lround(yr::clamp(want[k], 0.0f, 1.0f) * 255.0f)))); }
                        ++checked;
                        if (diff > TOLERANCE) {
                            if (over < 6) { std::printf("[hl_budget] (%u,%u) got %u %u %u, want %.1f %.1f %.1f\n", px, py, q[0], q[1], q[2], want[0] * 255, want[1] * 255, want[2] * 255); }
                            ++over;
                        }
                        if (diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                const bool stats = gotSmallScale == expectedSmallScale && gotSmallDropped == expectedSmallDropped &&
                                   lighting.shadowScale() == expectedScale && lighting.shadowDroppedCount() == 0;
                std::printf("[hl_budget] f%u: checked %d, shadowed %d, over %d (%.3f%%), max %d at (%d,%d); small scale %.4f/%.4f dropped %u/%u, big scale %.4f/%.4f dropped %u\n",
                            frame, checked, shadowed, over, 100.0f * float(over) / float(yr::max(checked, 1)), maxDiff, wx, wy, double(gotSmallScale),
                            double(expectedSmallScale), gotSmallDropped, expectedSmallDropped, double(lighting.shadowScale()), double(expectedScale),
                            lighting.shadowDroppedCount());
                return stats && checked > 0 && float(over) <= ALLOW_RATIO * float(checked) && shadowed > 200;
            }

        private:
            static constexpr uint32_t GROUND = 0xFF999999u, PILLAR = 0xFFD8D8D8u;
            static inline const vec2 PILLARS[4] = { vec2(170, 110), vec2(470, 120), vec2(220, 260), vec2(430, 250) };

            static const Light& lightAt(uint32_t i) {
                static Light L[LIGHTS];
                static bool made = false;
                if (!made) {
                    for (uint32_t k = 0; k < LIGHTS; ++k) {
                        const float x = 80.0f + float(k % 4) * 160.0f, y = 60.0f + float(k / 4) * 120.0f;
                        const float inten = 0.15f + 0.05f * float((k * 7) % 5);
                        const float range = 120.0f + 20.0f * float((k * 3) % 5);
                        L[k] = { 1, vec3(x, y, 70.0f + float(k % 3) * 10.0f), range, vec3(1, 0, 0), vec3(inten, inten * 0.9f, inten * 0.8f), 1, 1, 3.0f };
                    }
                    made = true;
                }
                return L[i];
            }

            /// Lighting2D::execute 와 같은 원 해상도·중요도(카메라 항등, 화면+띠 사각 [−80, 720] × [−45, 405]).
            static detail::ShadowAtlas2D::Request requestOf(const Light& L) {
                const float rangePx = L.range;
                uint32_t dists = yr::min(uint32_t(std::ceil(yr::max(2.0f * rangePx, 2.0f))), 8192u);
                dists += dists & 1u;
                const uint32_t angles = yr::max(uint32_t(std::ceil(6.28318531f * yr::max(rangePx, 1.0f))), 1u);
                const float xa = yr::max(L.pos.x - rangePx, -OX), xb = yr::min(L.pos.x + rangePx, float(W) + OX);
                float area = 0.0f;
                if (xb > xa) {
                    const float stepX = (xb - xa) / 32.0f;
                    for (int k = 0; k < 32; ++k) {
                        const float x = xa + (float(k) + 0.5f) * stepX - L.pos.x;
                        const float half = std::sqrt(yr::max(rangePx * rangePx - x * x, 0.0f));
                        const float ya = yr::max(L.pos.y - half, -OY), yb = yr::min(L.pos.y + half, float(H) + OY);
                        if (yb > ya) { area += (yb - ya) * stepX; }
                    }
                }
                const float bright = yr::max(L.color.x, yr::max(L.color.y, L.color.z));
                return { angles, dists, bright * area };
            }

            void buildHeightField() {
                hf.reset(int(GW), int(GH), vec2(OX, OY));
                for (int y = 0; y < int(GH); ++y) {
                    for (int x = 0; x < int(GW); ++x) {
                        const float wxp = float(x) + 0.5f - OX, wyp = float(y) + 0.5f - OY;
                        float hh = 0.0f;
                        for (const vec2& c : PILLARS) {
                            if (std::fabs(wxp - c.x) < 10.0f && std::fabs(wyp - c.y) < 10.0f) { hh = 50.0f; }
                        }
                        hf.at(x, y) = hh;
                    }
                }
            }

            bool nearEdge(const vec2& p) const {
                for (const vec2& c : PILLARS) {
                    const bool outer = std::fabs(p.x - c.x) < 12.0f && std::fabs(p.y - c.y) < 12.0f;
                    const bool inner = std::fabs(p.x - c.x) < 8.0f && std::fabs(p.y - c.y) < 8.0f;
                    if (outer && !inner) { return true; }
                }
                return false;
            }

            UniquePtr<PassGraph> gbufferNode;
            HeightField hf;
            Horizon hor[LIGHTS];
            detail::ShadowAtlas2D::Request requests[LIGHTS];
            detail::ShadowAtlas2D::Result small[LIGHTS], big[LIGHTS];
            float expectedSmallScale = 1.0f, expectedScale = 1.0f, gotSmallScale = -1.0f;
            uint32_t expectedSmallDropped = 0, gotSmallDropped = 999;
            SpritePipeline pipe;
            ShapeMaterial groundMat, pillarMat;
            ShapeRenderer groundR, pillarR;
            Transform2D<Affine::TRANSLATE> tf[LIGHTS];
            SceneLight2D<> lights[LIGHTS];
            Scene2D<> scene;
            View2D view;
            Lighting2D lighting;
        };
    }

    GpuTestBlock* createHlBudgetBlock() { return new HlBudgetBlock(); }
}
#endif // YR_LIGHT2D
