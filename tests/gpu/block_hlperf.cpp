// hlperf 블록(spec-32 HLg, 축 9 성능 블록): 2D 높이 라이팅 그림자의 GPU 시간을 빛 수·방식마다 잽니다. 통과 기준 없는 실측입니다(os2dperf 꼴).
// 해상도는 시험 틀 --size(측정은 --size 1920x1080, Release + YERM_GPU_PROFILE=ON). G 버퍼는 화면 + 사방 12.5% 띠.
// 시험 틀은 화면 노드가 없어 vsync 가 없으므로 블록이 update 에서 프레임 간격을 60 Hz 로 맞춥니다(sleepUntil — vsync 켬과 같은 조건, 측정 규칙).
//   장면  바닥(LIT SDF 사각, G 버퍼 전체, 높이 0) + 기둥 200(SDF 사각, 반변 8~20, 높이 20·40·60·80 넷 중 하나) + 벽 40(폴리라인 길이 60~200,
//         폭 10, BUTT, 높이 30·50 둘 중 하나) — 자리·크기는 LCG(띠 안). 빛: 방향광 하나(고도 35°, 각반지름 0.02) + 점광 N(자리 화면 안 LCG,
//         높이 60~120, 범위 화면 높이 / 4, 크기 4 — 넷에 하나는 스폿, 반각 0.5·0.9). 모든 빛 그림자 드리움.
//   단계  빛 N = 1·16·256 마다 horizon(Shadow2DMode::HORIZON, compute 길)·fragment(HORIZON, Horizon2DPath::FRAGMENT)·maxmip(MAX_MIP — 측정 후보,
//         compute 없는 백엔드는 건너뜀), N = 1·16 은 reference(REFERENCE, 표본 1·걸음 1 텍셀 — maxmip 과 같은 단단한 그림자, 256 은 너무 느림)도.
//         단계마다 PHASE 프레임(vsync 60 이면 2.5 초), 끝 프레임에서 GPU 측정(1 초 창 평균)의 노드 줄을 붙잡음 — 창 전체가 그 단계 안.
//   노드  gbuffer2d(G 버퍼 패스) · light2d.shadow(누적 compute·최댓값 밉 짓기) · light2d.seed·light2d.step(fragment 길 표본·걸음 열) ·
//         light2d(조명 패스 = 시험 틀 타깃). 합 = 이 다섯의 합.
//   결과  끝(passed)에 YR_LOG: 단계마다 노드별 ms·합·배분 배율(shadowScale·directionalShadowScale)·끈 빛 수. 그림은 마지막 단계라 대조하지 않음(noref).
#include "yr_gputest.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gpu_profile.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_system.h"
#include "../../src/core/yr_time.h"
#include "../../src/core/yr_transform.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/scene/yr_light2d.h"
#include "../../src/scene/yr_shape2d.h"

#include <cmath>
#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t PHASE = 150;
        constexpr uint32_t MAX_LIGHTS = 256;
        constexpr uint32_t PILLARS = 200, WALLS = 40;
        constexpr uint32_t NODES = 5;
        const char* const NODE_NAMES[NODES] = { "gbuffer2d", "light2d.shadow", "light2d.seed", "light2d.step", "light2d" };

        struct Phase {
            const char* name;
            uint32_t lights;
            Shadow2DMode mode;
            Horizon2DPath path;
        };
        const Phase PHASES[] = {
            { "n1_horizon", 1, Shadow2DMode::HORIZON, Horizon2DPath::COMPUTE },
            { "n1_fragment", 1, Shadow2DMode::HORIZON, Horizon2DPath::FRAGMENT },
            { "n1_maxmip", 1, Shadow2DMode::MAX_MIP, Horizon2DPath::AUTO },
            { "n1_reference", 1, Shadow2DMode::REFERENCE, Horizon2DPath::AUTO },
            { "n16_horizon", 16, Shadow2DMode::HORIZON, Horizon2DPath::COMPUTE },
            { "n16_fragment", 16, Shadow2DMode::HORIZON, Horizon2DPath::FRAGMENT },
            { "n16_maxmip", 16, Shadow2DMode::MAX_MIP, Horizon2DPath::AUTO },
            { "n16_reference", 16, Shadow2DMode::REFERENCE, Horizon2DPath::AUTO },
            { "n256_horizon", 256, Shadow2DMode::HORIZON, Horizon2DPath::COMPUTE },
            { "n256_fragment", 256, Shadow2DMode::HORIZON, Horizon2DPath::FRAGMENT },
            { "n256_maxmip", 256, Shadow2DMode::MAX_MIP, Horizon2DPath::AUTO },
        };
        constexpr uint32_t PHASE_COUNT = sizeof(PHASES) / sizeof(PHASES[0]);

        struct Lcg {
            uint32_t s;
            float next() { s = s * 1664525u + 1013904223u; return float(s >> 8) / 16777216.0f; }
            float range(float a, float b) { return a + (b - a) * next(); }
        };

        class HlPerfBlock final : public GpuTestBlock {
        public:
            ~HlPerfBlock() override {
                if (gbufferNode) { view.removeTarget(gbufferNode.get()); }
                lighting.clearTarget();
            }

            bool setup(PassGraph& node) override {
                const uint32_t w = node.getPass().width(), h = node.getPass().height();
                const uint32_t ox = detail::heightMarginOffset(uint32_t(std::lround(float(w) * 1.25f)), 0.125f);
                const uint32_t oy = detail::heightMarginOffset(uint32_t(std::lround(float(h) * 1.25f)), 0.125f);
                const uint32_t gw = w + 2 * ox, gh = h + 2 * oy;
                if (!pipe.create()) { YR_LOG("[hlperf] pipeline\n"); return false; }
                RenderPassCreationOptions go;
                go.width = gw; go.height = gh;
                go.color[0].format = TextureFormat::RGBA8_UNORM;
                go.color[0].sampledAfter = true;
                go.color[1].format = TextureFormat::RGBA16_FLOAT;
                go.color[1].sampledAfter = true;
                go.color[2].format = TextureFormat::RG8_UNORM;
                go.color[2].sampledAfter = true;
                RenderPass gp = Graphics::createRenderPass(go);
                if (!gp) { YR_LOG("[hlperf] gbuffer pass\n"); return false; }
                gbufferNode = makeUnique<PassGraph>(gp);
                gbufferNode->setDebugName("gbuffer2d");
                node.setDebugName("light2d");

                // 바닥·기둥·벽(LCG, 띠 안).
                Lcg r{ 4242u };
                bool ok = groundMat.create(pipe) && groundMat.setLit(true);
                const SdfShape ground = SdfShape::rect(vec2(float(w) * 0.5f, float(h) * 0.5f), vec2(float(gw) * 0.5f, float(gh) * 0.5f), 0xFF808080u);
                ok = ok && groundR.setShapes(&ground, 1);
                groundR.item.setMaterial(&groundMat);
                groundR.item.setSortPriority(-1);
                const float x0 = -float(ox), y0 = -float(oy), x1 = float(w + ox), y1 = float(h + oy);
                for (uint32_t k = 0; k < 4; ++k) {
                    ok = ok && pillarMat[k].create(pipe) && pillarMat[k].setLit(true) && pillarMat[k].setHeight(20.0f * float(k + 1));
                }
                for (uint32_t i = 0; i < PILLARS; ++i) {
                    const vec2 c(r.range(x0, x1), r.range(y0, y1));
                    const vec2 half(r.range(8, 20), r.range(8, 20));
                    pillars[i % 4].pushBack(SdfShape::rect(c, half, 0xFFD0D0D0u));
                }
                for (uint32_t k = 0; k < 4; ++k) {
                    ok = ok && pillarR[k].setShapes(pillars[k].data(), uint32_t(pillars[k].size()));
                    pillarR[k].item.setMaterial(&pillarMat[k]);
                }
                for (uint32_t k = 0; k < 2; ++k) { ok = ok && wallMat[k].create(pipe) && wallMat[k].setLit(true) && wallMat[k].setHeight(k == 0 ? 30.0f : 50.0f); }
                for (uint32_t i = 0; i < WALLS; ++i) {
                    const vec2 a(r.range(x0, x1), r.range(y0, y1));
                    const float ang = r.range(0, 6.2831853f), len = r.range(60, 200);
                    wallPoints[i * 2] = a;
                    wallPoints[i * 2 + 1] = vec2(a.x + std::cos(ang) * len, a.y + std::sin(ang) * len);
                }
                for (uint32_t k = 0; k < 2; ++k) {
                    for (uint32_t i = k; i < WALLS; i += 2) {
                        Polyline pl;
                        pl.points = &wallPoints[i * 2]; pl.count = 2; pl.width = 10.0f; pl.color = 0xFFC0C0C0u; pl.cap = LineCap::BUTT;
                        walls[k].pushBack(pl);
                    }
                    ok = ok && wallR[k].setLines(walls[k].data(), uint32_t(walls[k].size()));
                    wallR[k].item.setMaterial(&wallMat[k]);
                }
                ok = ok && scene.add(&groundR.item);
                for (uint32_t k = 0; k < 4; ++k) { ok = ok && scene.add(&pillarR[k].item); }
                for (uint32_t k = 0; k < 2; ++k) { ok = ok && scene.add(&wallR[k].item); }
                if (!ok) { YR_LOG("[hlperf] objects\n"); return false; }

                // 빛.
                const float range = float(h) * 0.25f;
                ok = dirL.setType(LightType::DIRECTIONAL) && dirL.setColor(vec3(0.3f, 0.3f, 0.32f)) && dirL.setElevation(35.0f * 3.14159265f / 180.0f) &&
                     dirL.setSourceRadius(0.02f);
                dirTf.setLocalRotation(complex(0.8f, 0.6f));
                dirL.source.attachTo(&dirTf);
                for (uint32_t i = 0; i < MAX_LIGHTS; ++i) {
                    const bool spot = i % 4 == 3;
                    ok = ok && lights[i].setType(spot ? LightType::SPOT : LightType::POINT) && lights[i].setColor(vec3(r.range(0.3f, 1.0f), r.range(0.3f, 1.0f), r.range(0.3f, 1.0f))) &&
                         lights[i].setHeight(r.range(60, 120)) && lights[i].setRange(range) && lights[i].setSourceRadius(4.0f);
                    if (spot) { ok = ok && lights[i].setSpotAngles(0.5f, 0.9f); }
                    tfs[i].setLocalPosition(vec2(r.range(0, float(w)), r.range(0, float(h))));
                    const float a = r.range(0, 6.2831853f);
                    tfs[i].setLocalRotation(complex(std::cos(a), std::sin(a)));
                    lights[i].source.attachTo(&tfs[i]);
                }
                ok = ok && scene.addLight(&dirL);
                if (!ok) { YR_LOG("[hlperf] lights\n"); return false; }

                const ScenePass gk = pipe.gbuffer();
                ok = view.addScene(&scene) && view.addTarget(gbufferNode.get(), 0, &gk, 1) && lighting.create() && lighting.setReferenceQuality(1, 1.0f) &&
                     lighting.setAmbient(vec3(0.08f, 0.08f, 0.08f)) && lighting.setSources(gp.colorTarget(0), gp.colorTarget(1), gp.colorTarget(2)) &&
                     lighting.setTarget(&node, 0);
                lighting.setView(&view);
                lighting.setGBufferNode(gbufferNode.get());
                if (!ok) { YR_LOG("[hlperf] lighting\n"); return false; }
                maxMipOk = lighting.setShadowMode(Shadow2DMode::MAX_MIP);
                Context::setGpuProfile(true);
                YR_LOG("[hlperf] %ux%u (G buffer %ux%u): pillars %u, walls %u, lights up to %u + directional, %u phases x %u frames, maxmip %s\n", w, h, gw, gh, PILLARS,
                       WALLS, MAX_LIGHTS, PHASE_COUNT, PHASE, maxMipOk ? "yes" : "skipped (no compute)");
                return true;
            }

            void update(uint32_t frame) override {
                if (frame == 0) { return; }
                // 60 Hz 걸음(vsync 흉내): 앞 프레임 몫이 남았으면 기다림, 밀렸으면 지금부터 다시.
                const TimePoint now = TimePoint::now();
                if (frame > 1 && now < nextTick) { sleepUntil(nextTick); }
                nextTick = (frame > 1 && now < nextTick ? nextTick : now) + Duration::ns(16666667);
                const uint32_t phase = (frame - 1) / PHASE;
                if (phase > 0 && (frame - 1) % PHASE == 0 && phase - 1 < PHASE_COUNT) { readGpu(phase - 1); }   // 앞 단계 끝(1 초 창이 그 단계 안)
                if (phase >= PHASE_COUNT || phase == current) { return; }
                enter(phase);
            }

            bool check(uint32_t, const ReadbackResult&) override { return true; }

            bool passed() const override {
                YR_LOG("[hlperf] %-14s %9s %9s %9s %9s %9s %9s  %s\n", "phase", "gbuffer", "shadow", "seed", "step", "light", "sum", "scale dirScale dropped");
                for (uint32_t p = 0; p < PHASE_COUNT; ++p) {
                    if (skipped[p]) { YR_LOG("[hlperf] %-14s skipped\n", PHASES[p].name); continue; }
                    float sum = 0;
                    for (uint32_t k = 0; k < NODES; ++k) { sum += ms[p][k]; }
                    YR_LOG("[hlperf] %-14s %9.4f %9.4f %9.4f %9.4f %9.4f %9.4f  %.3f %.3f %u\n", PHASES[p].name, double(ms[p][0]), double(ms[p][1]), double(ms[p][2]),
                           double(ms[p][3]), double(ms[p][4]), double(sum), double(scales[p]), double(dirScales[p]), dropped[p]);
                }
                return true;
            }

        private:
            void enter(uint32_t phase) {
                const Phase& ph = PHASES[phase];
                for (uint32_t i = 0; i < MAX_LIGHTS; ++i) {
                    const bool want = i < ph.lights;
                    if (want && !inScene[i]) { scene.addLight(&lights[i]); inScene[i] = true; }
                    if (!want && inScene[i]) { scene.removeLight(&lights[i]); inScene[i] = false; }
                }
                Shadow2DMode mode = ph.mode;
                if (mode == Shadow2DMode::MAX_MIP && !maxMipOk) { skipped[phase] = true; mode = Shadow2DMode::NONE; }
                if (mode == Shadow2DMode::HORIZON) { lighting.setHorizonPath(ph.path); }
                lighting.setShadowMode(mode);
                current = phase;
            }

            void readGpu(uint32_t phase) {
                const GpuProfile prof = Context::gpuProfile();
                for (const GpuProfileEntry& e : prof.entries) {
                    if (e.scope) { continue; }
                    for (uint32_t k = 0; k < NODES; ++k) {
                        if (e.samples > 0 && std::strcmp(e.name, NODE_NAMES[k]) == 0) { ms[phase][k] = e.averageMs; }
                    }
                }
                scales[phase] = lighting.shadowScale();
                dirScales[phase] = lighting.directionalShadowScale();
                dropped[phase] = lighting.shadowDroppedCount();
            }

            UniquePtr<PassGraph> gbufferNode;
            SpritePipeline pipe;
            ShapeMaterial groundMat, pillarMat[4];
            PolylineMaterial wallMat[2];
            ShapeRenderer groundR, pillarR[4];
            PolylineRenderer wallR[2];
            Array<SdfShape> pillars[4];
            vec2 wallPoints[WALLS * 2];
            Array<Polyline> walls[2];
            SceneLight2D<> dirL;
            Transform2D<Affine::ROTATE> dirTf;
            SceneLight2D<> lights[MAX_LIGHTS];
            Transform2D<Affine::TRANSLATE_ROTATE> tfs[MAX_LIGHTS];
            bool inScene[MAX_LIGHTS] = {};
            Scene2D<> scene;
            View2D view;
            Lighting2D lighting;
            bool maxMipOk = false;
            uint32_t current = ~0u;
            TimePoint nextTick;
            float ms[PHASE_COUNT][NODES] = {};
            float scales[PHASE_COUNT] = {}, dirScales[PHASE_COUNT] = {};
            uint32_t dropped[PHASE_COUNT] = {};
            bool skipped[PHASE_COUNT] = {};
        };
    }

    GpuTestBlock* createHlPerfBlock() { return new HlPerfBlock(); }
}
