// rtmaskpath 블록(spec-09d RTD-b 축 3): 광선 그림자 마스크(LitShadowMode::RAY_MASK)를 세 길로 같은 장면에 그려 찍는 패스의 세 칸
// (왼쪽 forward 평범 | 가운데 forward+ | 오른쪽 deferred)을 비교합니다. LitPipeline 하나(HDR, RAY_MASK)를 세 보기가 함께 쓰고, 보기마다 마스크
// 노드 하나(빌더는 하나)입니다.
//   forward    깊이·법선 선행 → RayShadowMask → 주 패스(깊이 공유 + LOAD). 빛 클러스터 끔(빛 블록 32 개만).
//   forward+   같은 꼴, 보기의 빛 클러스터 켬(마스크 컴퓨트·조명 모두 클러스터 판, 빛 번호 = 방향광 수 + 클러스터 빛 배열 번호).
//   deferred   사슬 나눔(yr_lit.h 머리말 "마스크 판"): G 버퍼 패스(gbufferPassOptions) → RayShadowMask(입력 = G 버퍼 깊이·첨부 2, GBUFFER)
//              → 조명 패스(DeferredLighting 마스크 판, 누적 shareFrom + LOAD) → forward 전용·반투명 패스(누적·깊이 shareFrom + LOAD).
//              빛 클러스터 켬(조명 패스 forward+ 마스크 판).
// 장면: 바닥 + 불투명 상자 넷 + 반투명 상자 하나 + 방향광 하나 + 점광 40 개 — 앞 무리 34 개(카메라 가까이, 점수 높음)와 뒤 무리 6 개(오른쪽
// 멀리, 세기 낮음 — 빛 번호 32 넘음: 마스크 둘째 구획, 빛 블록 밖). 뒤 무리 옆에 상자를 두어 점광 그림자가 바닥에 집니다.
// 프레임(--frames 6,7,8,9 로 찍음, 앞은 데움):
//   6  방향광 + 앞 무리 셋(나머지 세기 0). 세 칸 같음: forward+ 와 forward 다른 픽셀 ≤ 0.05%(실측 0), deferred 와 forward+ ≤ 0.5%
//      (G 버퍼 양자화, 실측 0).
//   7  빛 41 개. forward+ 와 deferred 다른 픽셀 ≤ 0.5%(실측 0). forward 는 뒤 무리가 블록 밖이라 어두움(기록만).
//   모든 프레임: forward+ 가 forward 보다 어두운 픽셀 ≤ 0.05%(블록 빛은 같고 forward+ 는 빛이 더할 뿐 — 실측 0, 빛 번호가 밀리면 어두워짐).
//   8  7 과 같고 뒤 무리의 광선 그림자 표시 끔: forward+·deferred 는 7 보다 밝은 픽셀 ≥ 1/120(둘째 구획의 비트가 그 빛 번호에 맞음 — 실측
//      1114·1110 = 0.97%, 마스크 단어를 덮어쓰면 0.45%), 어두운 픽셀 ≤ 0.02%, forward 는 7 과 다른 픽셀 ≤ 0.02%(블록 밖 빛은 forward 평범 판에 없음).
//   9  7 과 같고 마스크 셋 다 HALF. forward+·deferred 칸이 7 과 다른 픽셀 ≤ 1%(G 버퍼 법선 안내의 업샘플, 실측 0.3%).
// RAY_QUERY 가 없는 백엔드는 LitPipeline::create(…, RAY_MASK)·DeferredLighting::create 가 실패하는 길을 적고 그리지 않은 채 통과합니다.
// 장면 배치는 장 파일 stages/rtmaskpath.yrstage(spec-12 J4). 둘째 LitPipeline 의 머티리얼·그림자 칸·환경광·프레임마다 바꾸는 값은 코드.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/platform/yr_file.h"
#include "yr_gputest_stage_material.h"
#include "yr_gputest_stages_yrpack.h"
#include "../../src/scene/yr_ray_shadow_mask.h"
#include "../../src/math/yr_projection.h"
#include "subpass_full_vert_yrsh.h"
#include "rtmaskpath_blit_frag_yrsh.h"
#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        // 시험 손잡이 YR_PREPASS=surface(spec-09c RT4a): 깊이 선행을 표면 판(depthSurfacePrepass, RGBA16_FLOAT — 법선 맵 적용 법선)으로.
        const bool SURFACE_PREPASS = std::getenv("YR_PREPASS") && std::strcmp(std::getenv("YR_PREPASS"), "surface") == 0;
        class RtMaskPathBlock final : public GpuTestBlock, public PassRecorder {
        public:
            static constexpr uint32_t FRONT = 34, BACK = 6, LIGHTS = FRONT + BACK;

            RtMaskPathBlock() {
                for (View3D& view : views) {
                    View3D* v = &view;
                    v->addScene(&scene);
                    v->setExposure(0.8f);
                }
                scene.setAmbient(vec3(0.05f, 0.06f, 0.08f), vec3(0.02f, 0.015f, 0.01f));
                views[1].setLightClustersEnabled(true);
                views[2].setLightClustersEnabled(true);
            }
            ~RtMaskPathBlock() override {
                if (target) { target->setRecorder(nullptr); }
                for (uint32_t i = 0; i < 2; ++i) {
                    if (preNodes[i]) { views[i].removeTarget(preNodes[i].get()); }
                    if (mainNodes[i]) { views[i].removeTarget(mainNodes[i].get()); }
                }
                if (gNode) { views[2].removeTarget(gNode.get()); }
                if (fwdNode) { views[2].removeTarget(fwdNode.get()); }
                lighting.clearTarget();
                for (uint32_t i = 0; i < 3; ++i) {
                    views[i].setRayShadowMask(nullptr);
                    masks[i].setAccel(nullptr);
                }
                stage.unload();
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA16_FLOAT;
                return po;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (W < 96 || H < 64 || W % 3 != 0) { YR_LOG("[rtmaskpath] size must be at least 96x64 with a width divisible by 3\n"); return false; }
                pw = W / 3;
                const bool rq = Graphics::supports(GfxFeature::RAY_QUERY);
                if (!lit.create(LitOutput::HDR, LitShadowMode::RAY_MASK, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, SURFACE_PREPASS ? BitFlags<LitExtraKind>(LitExtraKind::SURFACE_PREPASS) : BitFlags<LitExtraKind>{})) {
                    YR_LOG("[rtmaskpath] LitPipeline::create(RAY_MASK) failed: RAY_QUERY %u result %u reason %u\n", unsigned(rq),
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    skipped = true;
                    if (!rq) { GpuTest::skipped("RAY_QUERY"); }
                    return !rq && Graphics::lastResult() == GfxResult::UNSUPPORTED && !lit.isCreated();
                }
                if (!lighting.create(lit) || !lighting.isRayShadowMask()) {
                    YR_LOG("[rtmaskpath] DeferredLighting::create (mask) (%u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                for (RayShadowMask& m : masks) {
                    if (!m.create()) { YR_LOG("[rtmaskpath] RayShadowMask::create (%u)\n", unsigned(Graphics::lastResult())); return false; }
                }
                if (!buildScene()) { return false; }
                if (!accel.setScene(&scene)) { YR_LOG("[rtmaskpath] SceneAccelBuilder::setScene\n"); return false; }

                // forward 두 칸: 깊이·법선 선행 → 마스크 → 주 패스
                Texture results[3];
                for (uint32_t i = 0; i < 2; ++i) {
                    RenderPassCreationOptions pre;
                    pre.width = pw;
                    pre.height = H;
                    pre.color[0].format = SURFACE_PREPASS ? TextureFormat::RGBA16_FLOAT : TextureFormat::RG16_FLOAT;
                    if (SURFACE_PREPASS) { YR_LOG("[rtmaskpath] prepass: surface (RGBA16_FLOAT, depthSurfacePrepass)\n"); }
                    pre.color[0].sampledAfter = true;
                    pre.depth.format = TextureFormat::D32_FLOAT;
                    pre.depth.store = StoreOp::STORE;
                    pre.depth.sampledAfter = true;
                    RenderPass pp = Graphics::createRenderPass(pre);
                    RenderPassCreationOptions mo;
                    mo.width = pw;
                    mo.height = H;
                    mo.color[0].format = TextureFormat::RGBA16_FLOAT;
                    mo.color[0].sampledAfter = true;
                    mo.depth.format = TextureFormat::D32_FLOAT;
                    mo.depth.load = LoadOp::LOAD;
                    mo.depth.shareFrom = pp;
                    RenderPass mp = pp ? Graphics::createRenderPass(mo) : RenderPass();
                    if (!mp) { YR_LOG("[rtmaskpath] forward passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                    preNodes[i] = makeUnique<PassGraph>(pp);
                    mainNodes[i] = makeUnique<PassGraph>(mp);
                    RayShadowMaskInput in;
                    in.depth = pp.depthTarget();
                    in.normal = pp.colorTarget(0);
                    views[i].setRayShadowMask(&masks[i]);
                    if (!masks[i].setInput(in) || !masks[i].setAccel(&accel)) { YR_LOG("[rtmaskpath] mask %u setInput / setAccel\n", i); return false; }
                    const ScenePass preKind = (SURFACE_PREPASS ? lit.depthSurfacePrepass() : lit.depthNormalPrepass());
                    const ScenePass mainKinds[2] = { lit.opaque(), lit.transparent() };
                    if (!views[i].addTarget(preNodes[i].get(), 0, &preKind, 1) || !views[i].addTarget(mainNodes[i].get(), 0, mainKinds, 2)) {
                        YR_LOG("[rtmaskpath] forward %u addTarget\n", i);
                        return false;
                    }
                    masks[i].setPredecessor(0, preNodes[i].get());
                    masks[i].setPredecessor(1, &accel);
                    mainNodes[i]->setPredecessor(1, &masks[i]);
                    results[i] = mp.colorTarget(0);
                }

                // deferred 칸: G 버퍼 패스 → 마스크 → 조명 패스 → forward 전용·반투명
                RenderPass gp = Graphics::createRenderPass(lit.gbufferPassOptions(pw, H));
                RenderPassCreationOptions lo;
                lo.width = pw;
                lo.height = H;
                lo.color[0].format = TextureFormat::RGBA16_FLOAT;
                lo.color[0].load = LoadOp::LOAD;
                lo.color[0].sampledAfter = true;
                lo.color[0].shareFrom = gp;
                RenderPass lp = gp ? Graphics::createRenderPass(lo) : RenderPass();
                RenderPassCreationOptions fo = lo;
                fo.depth.format = TextureFormat::D32_FLOAT;
                fo.depth.load = LoadOp::LOAD;
                fo.depth.shareFrom = gp;
                RenderPass fp = lp ? Graphics::createRenderPass(fo) : RenderPass();
                if (!fp) { YR_LOG("[rtmaskpath] deferred passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                gNode = makeUnique<PassGraph>(gp);
                lightNode = makeUnique<PassGraph>(lp);
                fwdNode = makeUnique<PassGraph>(fp);
                RayShadowMaskInput gin;
                gin.depth = gp.depthTarget();
                gin.normal = gp.colorTarget(2);
                gin.encoding = ProbeNormalEncoding::GBUFFER;
                views[2].setRayShadowMask(&masks[2]);
                if (!masks[2].setInput(gin) || !masks[2].setAccel(&accel)) { YR_LOG("[rtmaskpath] deferred mask setInput / setAccel\n"); return false; }
                const ScenePass gKind = lit.gbuffer();
                const ScenePass fKinds[2] = { lit.forwardOnly(), lit.transparent() };
                if (!views[2].addTarget(gNode.get(), 0, &gKind, 1) || !views[2].addTarget(fwdNode.get(), 0, fKinds, 2)) {
                    YR_LOG("[rtmaskpath] deferred addTarget\n");
                    return false;
                }
                if (!lighting.setTarget(lightNode.get(), 0)
                    || !lighting.setSources(gp.colorTarget(1), gp.colorTarget(2), gp.colorTarget(3), gp.depthTarget())) {
                    YR_LOG("[rtmaskpath] DeferredLighting setTarget / setSources\n");
                    return false;
                }
                lighting.setView(&views[2]);
                masks[2].setPredecessor(0, gNode.get());
                masks[2].setPredecessor(1, &accel);
                lightNode->setPredecessor(1, &masks[2]);   // 키 0 은 조명 패스(setTarget)
                fwdNode->setPredecessor(1, lightNode.get());
                results[2] = gp.colorTarget(0);

                ShaderModuleCreationOptions so{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                blitVs = Graphics::createShaderModule(so);
                so = { rtmaskpath_blit_frag_yrsh, rtmaskpath_blit_frag_yrsh_size };
                blitFs = Graphics::createShaderModule(so);
                PipelineCreationOptions bp;
                bp.vertexShader = &blitVs;
                bp.fragmentShader = &blitFs;
                bp.cullMode = Culling::NONE;
                bp.targets = node.getPass().targetLayout();
                blit = blitVs && blitFs ? Graphics::createPipeline(bp) : Pipeline();
                const Texture* list[3] = { &results[0], &results[1], &results[2] };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 3;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[rtmaskpath] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                node.setRecorder(this);
                node.setPredecessor(0, mainNodes[0].get());
                node.setPredecessor(1, mainNodes[1].get());
                node.setPredecessor(2, fwdNode.get());
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                for (uint32_t i = 0; i < LIGHTS; ++i) {
                    points[i]->setIntensity(frame == 6 && i >= 3 ? 0.0f : intensity(i));
                    points[i]->setRayShadow(!(frame == 8 && i >= FRONT));
                }
                for (RayShadowMask& m : masks) { m.setResolution(frame == 9 ? RayShadowMaskResolution::HALF : RayShadowMaskResolution::FULL); }
            }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                DrawItem d;
                d.pipeline = &blit;
                d.sets[0] = &blitSet;
                const int32_t push = int32_t(pw);
                d.push = &push;
                d.pushSize = sizeof(push);
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[rtmaskpath] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                auto value = [&](uint32_t x, uint32_t y, int c) -> float {
                    uint16_t h; std::memcpy(&h, p + (size_t(y) * W + x) * 8 + c * 2, 2);
                    const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                    const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                    return s ? -v : v;
                };
                Array<float> panel[3];
                for (uint32_t k = 0; k < 3; ++k) {
                    panel[k].resize(size_t(pw) * H * 3);
                    for (uint32_t y = 0; y < H; ++y) {
                        for (uint32_t x = 0; x < pw; ++x) {
                            for (int c = 0; c < 3; ++c) { panel[k][(size_t(y) * pw + x) * 3 + c] = value(k * pw + x, y, c); }
                        }
                    }
                }
                struct Diff { uint32_t over, darker, brighter, lit; float worst; };
                // a 를 기준으로 b 의 차: 성분마다 |차| ≤ 0.02 + 0.03 × 값 을 넘으면 넘음(합이 작으면 어두움)
                auto compare = [&](const Array<float>& a, const Array<float>& b) {
                    Diff d{ 0, 0, 0, 0, 0.0f };
                    for (size_t i = 0; i < size_t(pw) * H; ++i) {
                        bool bad = false, any = false;
                        float sa = 0.0f, sb = 0.0f;
                        for (int c = 0; c < 3; ++c) {
                            const float va = a[i * 3 + c], vb = b[i * 3 + c];
                            bad = bad || std::abs(va - vb) > 0.02f + 0.03f * yr::max(std::abs(va), std::abs(vb));
                            d.worst = yr::max(d.worst, std::abs(va - vb));
                            any = any || vb > 0.02f;
                            sa += va;
                            sb += vb;
                        }
                        d.lit += any ? 1u : 0u;
                        if (bad) {
                            ++d.over;
                            if (sb < sa) { ++d.darker; } else { ++d.brighter; }
                        }
                    }
                    return d;
                };
                const uint32_t total = pw * H;
                auto log = [&](const char* what, const Diff& d) {
                    YR_LOG("[rtmaskpath] frame %u: %s over %u of %u (darker %u, brighter %u, max %.4g), lit %u\n", frame, what, d.over, total, d.darker,
                           d.brighter, d.worst, d.lit);
                };
                const Diff plusVsForward = compare(panel[0], panel[1]);
                const Diff deferredVsPlus = compare(panel[1], panel[2]);
                log("forward+ vs forward", plusVsForward);
                log("deferred vs forward+", deferredVsPlus);
                if (plusVsForward.lit < total / 4) { YR_LOG("[rtmaskpath] frame %u: too few lit pixels\n", frame); return false; }
                bool ok = deferredVsPlus.over <= total / 200 && plusVsForward.darker <= total / 2000;
                if (frame == 6) { ok = ok && plusVsForward.over <= total / 2000; }
                if (frame == 7) {
                    for (uint32_t k = 0; k < 3; ++k) { full[k] = std::move(panel[k]); }
                    return ok;
                }
                if (full[0].empty()) { YR_LOG("[rtmaskpath] frame %u: no frame 7 reference (capture 7 too) — not judged\n", frame); return ok; }
                const char* names[3] = { "forward vs frame 7", "forward+ vs frame 7", "deferred vs frame 7" };
                Diff vs7[3];
                for (uint32_t k = 0; k < 3; ++k) {
                    vs7[k] = compare(full[k], panel[k]);
                    log(names[k], vs7[k]);
                }
                if (frame == 8) {
                    ok = ok && vs7[0].over <= total / 5000;
                    for (uint32_t k = 1; k < 3; ++k) { ok = ok && vs7[k].brighter >= total / 120 && vs7[k].darker <= total / 5000; }
                }
                if (frame == 9) {
                    for (uint32_t k = 1; k < 3; ++k) { ok = ok && vs7[k].over <= total / 100; }
                }
                return ok;
            }

        private:
            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, pw = 0;
            bool skipped = false;
            View3D views[3];
            Scene3D<> scene;
            SceneAccelBuilder accel;
            RayShadowMask masks[3];
            DeferredLighting lighting;
            LitPipeline lit;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자 — 놓인 부품은 수거 때 풀 칸·애셋 참조를 놓음)
            StageTestMaterialContext materialContext;
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageSceneContext stageContext{ &scene };
            Stage stage;
            SceneLight<>* points[LIGHTS] = {};   // 장의 p0~p39(앞 무리 34·뒤 무리 6)
            UniquePtr<PassGraph> preNodes[2], mainNodes[2], gNode, lightNode, fwdNode;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;
            Array<float> full[3];   // 프레임 7 의 칸

            static float intensity(uint32_t i) { return i >= FRONT ? 2.5f : 1.6f; }

            bool buildScene() {
                // 바닥·상자 일곱(4 = 반투명, 5·6 = 뒤 무리 사이)·방향광·점광 40(앞 무리 34 — x −3.4~3.4·z 4.5~9.5 격자, 높이 1.2 / 뒤 무리 6 —
                // 오른쪽 멀리 두 줄, 낮게, 모두 광선 그림자 표시)·카메라는 장 파일(spec-12 J4). 점광 세기·표시는 update 가 프레임마다 정함
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[rtmaskpath] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;
#else
                const uint32_t threads = 2;
#endif
                assets = makeUnique<AssetManager>(threads);
                assets->addLoader<StageRecord>();
                materialContext.lit = &lit;
                if (!assets->addLoader<StageTestMaterial>(&materialContext) || !stageContext.registerParts<StageTestMaterial>(registry)) {
                    YR_LOG("[rtmaskpath] stage loaders\n");
                    return false;
                }
                if (!stage.loadSync(*assets, "stages/rtmaskpath.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[rtmaskpath] stage rtmaskpath state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                const auto camC = stage.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                if (!camC) { YR_LOG("[rtmaskpath] stage camera\n"); return false; }
                for (View3D& v : views) {
                    if (!camC->applyTo(v)) { YR_LOG("[rtmaskpath] stage camera\n"); return false; }
                }
                for (uint32_t i = 0; i < LIGHTS; ++i) {
                    char key[8];
                    std::snprintf(key, sizeof(key), "p%u", i);
                    const auto lc = stage.find(StageKey(key)).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
                    if (!lc) { YR_LOG("[rtmaskpath] stage light %s\n", key); return false; }
                    points[i] = lc->light;
                }
                const StageSceneContext::Stats stats = stageContext.stats();
                if (stats.itemsRegistered != 8) { YR_LOG("[rtmaskpath] stage items %u\n", stats.itemsRegistered); return false; }
                // forward+ 변형이 마스크 판에도 붙음(불투명·반투명) — 바닥과 반투명 상자(box4)의 머티리얼
                const auto floorC = stage.find(StageKey("floor")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
                const auto glassC = stage.find(StageKey("box4")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
                if (!floorC || !glassC || !floorC->item || !glassC->item) { YR_LOG("[rtmaskpath] stage floor or box4\n"); return false; }
                const LitMaterial* floorMat = static_cast<const LitMaterial*>(floorC->item->getMaterial());
                const LitMaterial* glassMat = static_cast<const LitMaterial*>(glassC->item->getMaterial());
                if (!floorMat->hasLightClusterShaders(lit.opaque()) || !glassMat->hasLightClusterShaders(lit.transparent())
                    || !floorMat->usesRayShadowMaskViewSet(lit.opaque()) || !floorMat->hasPass(lit.gbuffer())) {
                    YR_LOG("[rtmaskpath] cluster variant / mask flag / G buffer recipe\n");
                    return false;
                }
                return true;
            }
        };
    }

    GpuTestBlock* createRtMaskPathBlock() { return new RtMaskPathBlock; }
}
