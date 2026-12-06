// rtmaskgi 블록(spec-09d RTD-b 축 4): 광선 그림자 마스크 + 프로브 GI(LitShadowMode::RAY_MASK + LitIndirectMode::PROBES — 프로브 마스크 판)와
// 프로브 맞은 점의 점·스폿 그림자 칸(ProbeGIBudget::localShadow). 찍는 패스의 왼쪽 칸이 프로브 마스크 판(깊이·법선 선행 하나를 RayShadowMask 와
// ProbeGI 가 함께 읽음), 오른쪽 칸은 같은 장면의 마스크 판(AMBIENT, 프로브 없음 — 둘째 LitPipeline·보기·마스크 노드)입니다.
//   장면  넓은 바닥(y = 0)·천장(y = 3)과 그 사이를 막는 벽(z = 0, 높이 3)으로 공간을 둘로 나누고, 점광 A(범위 8)를 벽 너머(z > 0)에 둡니다.
//         카메라는 벽 이쪽(z < 0)의 바닥만 내려다봅니다(벽·너머는 보기 밖). 반구 환경광 0, 부피 끔(맞은 점의 간접 0 — 한 번 튕김),
//         표면 프로브는 프레임마다 모두 새로(updateFraction 1, 히스테리시스 0). 그래서 왼쪽 바닥 = 마스크 직접광 + 프로브(이쪽 맞은 점의 직접광).
//         벽 이쪽에 점광 B 와 그 앞 상자(바닥에 그림자)를 두고, 마지막 구간에서만 켭니다.
//   구간(프레임 열 개씩, 끝 프레임을 찍음 — --frames 10,20,30,40,50. 손잡이·머티리얼 바꿈이 한두 프레임 늦게 닿으므로 구간 끝에서 봄). 평균은 왼쪽 칸:
//     10  A, 벽 불투명, localShadow 켬: 직접광은 벽에 가리고(마스크) 이쪽 맞은 점도 그림자라 거의 검음(평균 ≤ 0.002).
//     20  A, 벽 불투명, localShadow 끔: 이쪽 맞은 점(위를 보는 바닥)이 벽 너머 빛을 그대로 받아 GI 로 샘(평균 ≥ 0.01 이고 10 의 10 배 이상).
//     30  A, 벽 반투명(BLENDED — TLAS 마스크 0x02), localShadow 켬: 마스크 직접광이 벽을 지나고(반투명은 그림자 없음), 맞은 점 그림자 광선도
//         0x01 만 봐 벽을 지남(spec-09d RTD-b, 사용자 2026-11-13). 40 과 다른 픽셀 ≤ 0.5%.
//     40  A, 벽 반투명, localShadow 끔(기준): 30 과 같아야 하고 20 보다 밝음(직접광이 더해짐).
//     50  B 만, 모든 항목의 대표 알베도 0(프로브 0): 왼쪽(프로브 마스크 판)과 오른쪽(마스크 판)이 같아야 함 — 다른 픽셀 ≤ 0.05%, 상자 그림자가
//         있음(오른쪽에서 B 가 닿는 픽셀 중 어두운 픽셀 ≥ 1%). 프로브 마스크 판이 합친 값·저장 버퍼 배열로 마스크를 바르게 읽는지 봅니다.
// RAY_QUERY 가 없는 백엔드는 LitPipeline::create(…, RAY_MASK, …, PROBES) 가 실패하는 길을 적고 그리지 않은 채 통과합니다.
// 장면 배치는 장 파일 stages/rtmaskgi.yrstage(+ 반투명 벽 stages/mats/glass_ds)(spec-12 J4). 둘째 LitPipeline 의 머티리얼·그림자 칸·환경광·프레임마다 바꾸는 값은 코드.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/platform/yr_file.h"
#include "yr_gputest_stage_material.h"
#include "yr_gputest_stages_yrpack.h"
#include "../../src/scene/yr_probe_gi.h"
#include "../../src/scene/yr_ray_shadow_mask.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"
#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        // 시험 손잡이 YR_PREPASS=surface(spec-09c RT4a): 깊이 선행을 표면 판(depthSurfacePrepass, RGBA16_FLOAT — 법선 맵 적용 법선)으로.
        const bool SURFACE_PREPASS = std::getenv("YR_PREPASS") && std::strcmp(std::getenv("YR_PREPASS"), "surface") == 0;
        class RtMaskGiBlock final : public GpuTestBlock, public PassRecorder {
        public:
            RtMaskGiBlock() {
                for (View3D* v : { &probeView, &refView }) { v->addScene(&scene); }
                scene.setAmbient(vec3(0, 0, 0), vec3(0, 0, 0));
            }
            ~RtMaskGiBlock() override {
                if (target) { target->setRecorder(nullptr); }
                for (uint32_t i = 0; i < 2; ++i) {
                    View3D& v = i == 0 ? probeView : refView;
                    if (preNodes[i]) { v.removeTarget(preNodes[i].get()); }
                    if (mainNodes[i]) { v.removeTarget(mainNodes[i].get()); }
                    v.setRayShadowMask(nullptr);
                    masks[i].setAccel(nullptr);
                }
                probeView.setProbeGI(nullptr);
                probe.setAccel(nullptr);
                stage.unload();   // 벽이 반투명 머티리얼을 쥔 채일 수 있어 항목을 먼저 놓음
                glass.reset();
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
                if (W < 128 || H < 64 || (W & 1u)) { YR_LOG("[rtmaskgi] size must be at least 128x64 with an even width\n"); return false; }
                pw = W / 2;
                const bool rq = Graphics::supports(GfxFeature::RAY_QUERY);
                if (!lit.create(LitOutput::HDR, LitShadowMode::RAY_MASK, LitVertexFormat::FLOAT, LitIndirectMode::PROBES, SURFACE_PREPASS ? BitFlags<LitExtraKind>(LitExtraKind::SURFACE_PREPASS) : BitFlags<LitExtraKind>{})) {
                    YR_LOG("[rtmaskgi] LitPipeline::create(RAY_MASK, PROBES) failed: RAY_QUERY %u result %u reason %u\n", unsigned(rq),
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    skipped = true;
                    if (!rq) { GpuTest::skipped("RAY_QUERY"); }
                    return !rq && !lit.isCreated();
                }
                if (!refLit.create(LitOutput::HDR, LitShadowMode::RAY_MASK, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, SURFACE_PREPASS ? BitFlags<LitExtraKind>(LitExtraKind::SURFACE_PREPASS) : BitFlags<LitExtraKind>{})) { YR_LOG("[rtmaskgi] reference LitPipeline (%u)\n", unsigned(Graphics::lastResult())); return false; }
                ProbeGIOptions po;
                po.clipmapCells = 16;
                if (!probe.create(po) || !masks[0].create() || !masks[1].create()) {
                    YR_LOG("[rtmaskgi] ProbeGI / RayShadowMask create (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                accel.setGeometryAccess(SceneGeometryAccess::POOL);
                if (!buildScene()) { return false; }
                if (!accel.setScene(&scene)) { YR_LOG("[rtmaskgi] SceneAccelBuilder::setScene\n"); return false; }
                ProbeGIBudget b;
                b.updateFraction = 1.0f;
                b.hysteresis = 0.0f;
                b.volumeUpdateFraction = 0.0f;
                if (!probe.setBudget(b)) { YR_LOG("[rtmaskgi] setBudget\n"); return false; }

                Texture results[2];
                for (uint32_t i = 0; i < 2; ++i) {
                    View3D& v = i == 0 ? probeView : refView;
                    const LitPipeline& p = i == 0 ? lit : refLit;
                    RenderPassCreationOptions pre;
                    pre.width = pw;
                    pre.height = H;
                    pre.color[0].format = SURFACE_PREPASS ? TextureFormat::RGBA16_FLOAT : TextureFormat::RG16_FLOAT;
                    if (SURFACE_PREPASS) { YR_LOG("[rtmaskgi] prepass: surface (RGBA16_FLOAT, depthSurfacePrepass)\n"); }
                    pre.color[0].sampledAfter = true;
                    pre.depth.format = TextureFormat::D32_FLOAT;
                    pre.depth.store = StoreOp::STORE;
                    pre.depth.sampledAfter = true;
                    RenderPass prePass = Graphics::createRenderPass(pre);
                    RenderPassCreationOptions mo;
                    mo.width = pw;
                    mo.height = H;
                    mo.color[0].format = TextureFormat::RGBA16_FLOAT;
                    mo.color[0].sampledAfter = true;
                    mo.depth.format = TextureFormat::D32_FLOAT;
                    mo.depth.load = LoadOp::LOAD;
                    mo.depth.shareFrom = prePass;
                    RenderPass mainPass = prePass ? Graphics::createRenderPass(mo) : RenderPass();
                    if (!mainPass) { YR_LOG("[rtmaskgi] passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                    preNodes[i] = makeUnique<PassGraph>(prePass);
                    mainNodes[i] = makeUnique<PassGraph>(mainPass);
                    v.setRayShadowMask(&masks[i]);
                    RayShadowMaskInput min;
                    min.depth = prePass.depthTarget();
                    min.normal = prePass.colorTarget(0);
                    if (!masks[i].setInput(min) || !masks[i].setAccel(&accel)) { YR_LOG("[rtmaskgi] mask %u setInput / setAccel\n", i); return false; }
                    if (i == 0) {
                        probeView.setProbeGI(&probe);
                        ProbeGIInput pin;
                        pin.depth = prePass.depthTarget();
                        pin.normal = prePass.colorTarget(0);
                        if (!probe.setInput(pin) || !probe.setAccel(&accel)) { YR_LOG("[rtmaskgi] probe setInput / setAccel\n"); return false; }
                    }
                    const ScenePass preKind = (SURFACE_PREPASS ? p.depthSurfacePrepass() : p.depthNormalPrepass());
                    const ScenePass mainKinds[2] = { p.opaque(), p.transparent() };
                    if (!v.addTarget(preNodes[i].get(), 0, &preKind, 1) || !v.addTarget(mainNodes[i].get(), 0, mainKinds, 2)) {
                        YR_LOG("[rtmaskgi] view %u addTarget\n", i);
                        return false;
                    }
                    // 그래프: 선행 → (마스크·프로브 — 빌더 뒤) → 주 → 블록 타깃
                    masks[i].setPredecessor(0, preNodes[i].get());
                    masks[i].setPredecessor(1, &accel);
                    mainNodes[i]->setPredecessor(1, &masks[i]);   // 키 0 은 보기(addTarget)
                    if (i == 0) {
                        probe.setPredecessor(0, preNodes[i].get());
                        probe.setPredecessor(1, &accel);
                        mainNodes[i]->setPredecessor(2, &probe);
                    }
                    results[i] = mainPass.colorTarget(0);
                }

                ShaderModuleCreationOptions so{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                blitVs = Graphics::createShaderModule(so);
                so = { subpass_blit_frag_yrsh, subpass_blit_frag_yrsh_size };
                blitFs = Graphics::createShaderModule(so);
                PipelineCreationOptions bp;
                bp.vertexShader = &blitVs;
                bp.fragmentShader = &blitFs;
                bp.cullMode = Culling::NONE;
                bp.targets = node.getPass().targetLayout();
                blit = blitVs && blitFs ? Graphics::createPipeline(bp) : Pipeline();
                const Texture* list[2] = { &results[0], &results[1] };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[rtmaskgi] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                node.setRecorder(this);
                node.setPredecessor(0, mainNodes[0].get());
                node.setPredecessor(1, mainNodes[1].get());
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                const uint32_t segment = segmentOf(frame);
                const bool translucent = segment == 2 || segment == 3;
                wallItem->setMaterial(translucent ? static_cast<Material*>(glass.get()) : wallMat);
                wallItem->setPassMaterial((SURFACE_PREPASS ? refLit.depthSurfacePrepass() : refLit.depthNormalPrepass()), translucent ? nullptr : &refMats[1]);
                wallItem->setPassMaterial(refLit.opaque(), translucent ? nullptr : &refMats[1]);
                wallItem->setPassMaterial(refLit.transparent(), translucent ? &refGlass : nullptr);
                lightA->setIntensity(segment == 4 ? 0.0f : 12.0f);
                lightB->setIntensity(segment == 4 ? 6.0f : 0.0f);
                const float albedo = segment == 4 ? 0.0f : 0.8f;
                for (RenderItem3D<>* it : items) { it->setRepresentativeColor(vec3(albedo, albedo, albedo), vec3(0, 0, 0)); }
                ProbeGIBudget b = probe.getBudget();
                b.localShadow = segment == 0 || segment == 2 || segment == 4;
                probe.setBudget(b);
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
                    YR_LOG("[rtmaskgi] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                auto value = [&](uint32_t x, uint32_t y, int c) -> float {
                    uint16_t h; std::memcpy(&h, p + (size_t(y) * W + x) * 8 + c * 2, 2);
                    const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                    const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                    return s ? -v : v;
                };
                const size_t n = size_t(pw) * H;
                Array<float> left(n * 3), right(n * 3);
                double sum = 0.0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < pw; ++x) {
                        for (int c = 0; c < 3; ++c) {
                            const size_t i = (size_t(y) * pw + x) * 3 + c;
                            left[i] = value(x, y, c);
                            right[i] = value(pw + x, y, c);
                            sum += left[i];
                        }
                    }
                }
                const double mean = sum / double(n * 3);
                const uint32_t segment = segmentOf(frame);
                means[segment] = mean;
                YR_LOG("[rtmaskgi] frame %u (segment %u: light %s, %s wall, localShadow %s): left mean %.5g\n", frame, segment, segment == 4 ? "B" : "A",
                       segment == 2 || segment == 3 ? "translucent" : "opaque", segment == 1 || segment == 3 ? "off" : "on", mean);
                if (frame % 10 != 0) { return true; }
                auto over = [&](const Array<float>& a, const Array<float>& b) {
                    uint32_t count = 0;
                    for (size_t i = 0; i < n; ++i) {
                        for (int c = 0; c < 3; ++c) {
                            const float va = a[i * 3 + c], vb = b[i * 3 + c];
                            if (std::abs(va - vb) > 0.01f + 0.03f * yr::max(va, vb)) { ++count; break; }
                        }
                    }
                    return count;
                };
                if (segment == 0) { return mean <= 0.002; }
                if (segment == 1) { return mean >= 0.01 && (means[0] < 0.0 || mean >= 10.0 * means[0]); }
                if (segment == 2) { segment2 = std::move(left); return true; }
                if (segment == 3) {
                    bool ok = means[1] < 0.0 || mean > means[1] * 1.05;
                    if (!segment2.empty()) {
                        const uint32_t o = over(segment2, left);
                        YR_LOG("[rtmaskgi] frame %u vs translucent localShadow on: over %u of %u (its mean %.5g)\n", frame, o, unsigned(n), means[2]);
                        ok = ok && o <= n / 200;
                    }
                    return ok;
                }
                // 구간 4: 프로브 마스크 판 = 마스크 판(프로브 0), 상자 그림자가 있음
                const uint32_t o = over(right, left);
                uint32_t lit = 0, dark = 0;
                for (size_t i = 0; i < n; ++i) {
                    const float s = right[i * 3] + right[i * 3 + 1] + right[i * 3 + 2];
                    if (s > 0.05f) { ++lit; } else { ++dark; }
                }
                YR_LOG("[rtmaskgi] frame %u: probe mask vs mask over %u of %u, reference lit %u dark %u\n", frame, o, unsigned(n), lit, dark);
                return o <= n / 2000 && lit >= n / 10 && dark >= n / 100;
            }

        private:
            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, pw = 0;
            bool skipped = false;
            View3D probeView, refView;
            Scene3D<> scene;
            SceneAccelBuilder accel;
            ProbeGI probe;
            RayShadowMask masks[2];
            LitPipeline lit, refLit;
            LitMaterial refMats[3], refGlass;   // 마스크 판(둘째 LitPipeline — 코드): 바닥, 벽, 천장 · 반투명 벽
            // 장(소멸 차례: 반투명 벽 → 장 → 맥락 → 등록표 → 관리자 — 놓인 부품은 수거 때 풀 칸·애셋 참조를 놓음)
            StageTestMaterialContext materialContext;
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageSceneContext stageContext{ &scene };
            Stage stage;
            AssetRef<StageTestMaterial> glass;   // 프로브 마스크 판 반투명 벽(stages/mats/glass_ds — 구간 2·3 에 벽에 끼움)
            RenderItem3D<>* items[4] = {};        // 바닥, 벽, 천장, 상자(장 차례)
            RenderItem3D<>* wallItem = nullptr;
            Material* wallMat = nullptr;          // 장의 불투명 벽 머티리얼(matte_ds)
            SceneLight<>* lightA = nullptr;
            SceneLight<>* lightB = nullptr;
            UniquePtr<PassGraph> preNodes[2], mainNodes[2];
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;
            double means[5] = { -1, -1, -1, -1, -1 };   // 구간마다(왼쪽 칸)
            Array<float> segment2;                // 반투명·켬 구간의 왼쪽 칸

            static uint32_t segmentOf(uint32_t frame) { return frame == 0 ? 0 : yr::min((frame - 1) / 10, 4u); }

            bool buildScene() {
                // 바닥(위를 봄)·벽(z = 0, −Z 쪽을 봄 — 양면)·천장(아래를 봄, 모두 x ±20)·상자(B 와 바닥 사이)·점광 A·B(광선 그림자 표시, 세기는
                // update)·카메라는 장 파일(spec-12 J4). 모든 항목 DYNAMIC(대표 알베도를 구간마다 바꿈 — STATIC 은 첫 값에 머묾). 프로브 마스크 판
                // 머티리얼은 장(materialContext.lit = lit), 반투명 벽도 같은 로더(glass_ds), 마스크 판은 둘째 LitPipeline 이라 코드에서 만들어 setPassMaterial
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[rtmaskgi] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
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
                    YR_LOG("[rtmaskgi] stage loaders\n");
                    return false;
                }
                if (!stage.loadSync(*assets, "stages/rtmaskgi.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[rtmaskgi] stage rtmaskgi state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                {
                    AssetReceipt<StageTestMaterial> r;
                    assets->order<StageTestMaterial>("stages/mats/glass_ds", &r);
                    if (!assets->wait(r.order()) || r.status() != AssetReceipt<StageTestMaterial>::Status::RECEIVED) {
                        YR_LOG("[rtmaskgi] glass_ds result %u detail %u\n", unsigned(r.result()), r.detail());
                        return false;
                    }
                    glass = r.ref();
                }
                const auto camC = stage.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                const auto aC = stage.find(StageKey("lampA")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
                const auto bC = stage.find(StageKey("lampB")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
                if (!camC || !aC || !bC || !camC->applyTo(probeView) || !camC->applyTo(refView)) { YR_LOG("[rtmaskgi] stage camera or lights\n"); return false; }
                lightA = aC->light;
                lightB = bC->light;
                const StageSceneContext::Stats stats = stageContext.stats();
                if (stats.itemsRegistered != 4) { YR_LOG("[rtmaskgi] stage items %u\n", stats.itemsRegistered); return false; }
                bool ok = true;
                for (int k = 0; k < 3; ++k) {
                    ok = ok && refMats[k].create(refLit, LitMode::SOLID) && refMats[k].setBaseColor(vec4(0.8f, 0.8f, 0.8f, 1)) && refMats[k].setRoughness(0.9f)
                        && refMats[k].setDoubleSided(true);
                }
                ok = ok && refGlass.create(refLit, LitMode::BLENDED) && refGlass.setBaseColor(vec4(0.8f, 0.8f, 0.8f, 0.3f)) && refGlass.setDoubleSided(true);
                const char* keys[4] = { "floor", "wall", "ceiling", "box" };
                const int material[4] = { 0, 1, 2, 0 };
                for (int i = 0; i < 4; ++i) {
                    const auto ri = stage.find(StageKey(keys[i])).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
                    if (!ri || !ri->item) { YR_LOG("[rtmaskgi] stage item %s\n", keys[i]); return false; }
                    items[i] = ri->item;
                    for (const ScenePass k : { (SURFACE_PREPASS ? refLit.depthSurfacePrepass() : refLit.depthNormalPrepass()), refLit.opaque(), refLit.transparent() }) { items[i]->setPassMaterial(k, &refMats[material[i]]); }
                }
                wallItem = items[1];
                wallMat = wallItem->getMaterial();
                const LitMaterial* matte = static_cast<const LitMaterial*>(items[0]->getMaterial());
                if (ok && (!matte->usesProbeViewSet(lit.opaque()) || !matte->usesRayShadowMaskViewSet(lit.opaque())
                           || !glass->usesProbeViewSet(lit.transparent()) || !glass->usesRayShadowMaskViewSet(lit.transparent())
                           || refMats[0].usesProbeViewSet(refLit.opaque()))) {
                    YR_LOG("[rtmaskgi] probe + mask view set flags\n");
                    return false;
                }
                if (!ok) { YR_LOG("[rtmaskgi] materials (%u)\n", unsigned(Graphics::lastResult())); return false; }
                return true;
            }
        };
    }

    GpuTestBlock* createRtMaskGiBlock() { return new RtMaskGiBlock; }
}
