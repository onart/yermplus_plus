// rtshadow 블록(spec-09a RT2): 같은 lit 장면을 방향광 그림자 맵(LitShadowMode::SHADOW_MAP)과 ray query(RAY_QUERY)로 그려, 찍는 패스의
// 왼쪽 절반(그림자 맵)과 오른쪽 절반(ray query)을 비교합니다. 둘 다 LitOutput::HDR(RGBA16F) forward(깊이 선행 → 불투명)입니다.
// 장면: 원근 카메라가 바닥 + 상자 넷(lighting 블록과 같은 배치)을 봄. 방향광(캐스케이드 하나 — 아틀라스 2048² 전체) + 점광 하나(그림자 없음)
// + 반구 환경광. 씬 하나에 SceneAccelBuilder 하나(오른쪽 노드의 선행), 보기 둘(왼쪽 = 그림자 맵 종류, 오른쪽 = ray query 종류). 항목의
// 기본 머티리얼은 그림자 맵 판이고 ray query 판 종류에는 덮어쓰기(setPassMaterial)로 ray query 판 머티리얼을 줍니다.
// 검사: 두 절반의 차가 성분마다 |차| ≤ 0.02 + 0.03 × 값을 넘는 픽셀 ≤ 0.5%(그림자 가장자리 — PCF 3×3 반그늘·깊이 바이어스와 광선 하나의
// 딱딱한 가장자리가 다름), 그려진 픽셀이 넉넉히 있음. 그림자 자체가 지는지는 돌연변이(ray query 판이 늘 1)로 봅니다.
// 프레임 3 부터 앞 상자 하나(DYNAMIC, 그림자가 보이는 쪽)를 프레임마다 옮겨 TLAS 다시 빌드 길도 탑니다(두 절반 같은 위치).
// RAY_QUERY 가 없는 백엔드는 LitPipeline::create(…, RAY_QUERY) 가 실패하는 길(lastResult·lastReason)을 적고 아무것도 그리지 않은 채 통과합니다.
// 측정(spec-09a RT2 "S3e 꼴 N=1만·2만"): YR_RTSHADOW_SCATTER=N 이면 카메라 뒤(z −60~−20, 보기·캐스케이드 밖이라 그림에 안 듦, 빛 쪽 광선도
// 닿지 않음)에 작은 상자 N 개를 흩어 TLAS 에만 넣습니다. YR_RTSHADOW_MOTION=dynamic 이면 그 상자들이 DYNAMIC 이고 프레임마다 움직여
// TLAS 를 매 프레임 다시 모으고 빌드합니다(기본 static — 첫 빌드 뒤 그대로). YR_RTSHADOW_UNIQUE=1 이면 상자마다 메시가 따로(BLAS N 개,
// 기본은 메시 하나 — BLAS 하나). YR_RTSHADOW_NOACCEL=1 이면 빌더를 씬에 붙이지 않습니다(같은 장면의 기준 시간, 오른쪽은 그리지 않아
// 검사를 건너뜀). 마지막 찍는 프레임에서 프레임 1·2 시간과 프레임 11 부터의 평균 프레임 시간(tick 사이 벽시계), 가속 구조 메모리를 적습니다.
// 장면 배치는 장 파일 stages/rtshadow.yrstage(spec-12 J4). 둘째 LitPipeline 의 머티리얼·그림자 칸·환경광·프레임마다 바꾸는 값은 코드.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/platform/yr_file.h"
#include "yr_gputest_stage_material.h"
#include "yr_gputest_stages_yrpack.h"
#include "../../src/math/yr_projection.h"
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
        class RtShadowBlock final : public GpuTestBlock, public PassRecorder {
        public:
            RtShadowBlock() {
                for (View3D* v : { &mapView, &rayView }) {
                    v->addScene(&scene);
                    v->setExposure(0.8f);
                }
                scene.setAmbient(vec3(0.08f, 0.09f, 0.12f), vec3(0.03f, 0.02f, 0.015f));
                dirDir = vec3(0.6f, -0.4f, 0.5f);   // 낮은 해(그림자가 길어 화면의 큰 몫)
                dirDir = dirDir / dirDir.length();   // 캐스케이드(csmCascade)의 빛 방향. 장의 sun 회전은 fromZ(dirDir) 값
                cascadeView.addScene(&scene);
                cascadeView.setLightsEnabled(false);
                cascadeView.camera.attachTo(&cascadeT);
            }
            ~RtShadowBlock() override {
                if (target) { target->setRecorder(nullptr); }
                if (mapNode) { mapView.removeTarget(mapNode.get()); }   // 건너뛴 길(RAY_QUERY 없음)에서는 노드가 없음
                if (rayNode) { rayView.removeTarget(rayNode.get()); }
                atlas.clearTarget();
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
                if (W < 64 || H < 64 || (W & 1u)) { YR_LOG("[rtshadow] size must be at least 64x64 with an even width\n"); return false; }
                half = W / 2;
                if (!rayLit.create(LitOutput::HDR, LitShadowMode::RAY_QUERY)) {
                    const bool rq = Graphics::supports(GfxFeature::RAY_QUERY);
                    YR_LOG("[rtshadow] LitPipeline::create(RAY_QUERY) failed: RAY_QUERY %u result %u reason %u\n", unsigned(rq),
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    skipped = true;
                    if (!rq) { GpuTest::skipped("RAY_QUERY"); }
                    return !rq && Graphics::lastResult() == GfxResult::UNSUPPORTED && !rayLit.isCreated();
                }
                if (rayLit.getShadowMode() != LitShadowMode::RAY_QUERY || !rayLit.create(LitOutput::HDR, LitShadowMode::RAY_QUERY)) {
                    YR_LOG("[rtshadow] shadow mode getter or re-create with the same mode\n");
                    return false;
                }
                if (!Graphics::supportsFormat(TextureFormat::RGBA16_FLOAT, FormatUsage::COLOR_TARGET)) { YR_LOG("[rtshadow] RGBA16_FLOAT unsupported\n"); return false; }
                if (!mapLit.create(LitOutput::HDR) || !buildScene() || !buildShadow()) { return false; }

                RenderPassCreationOptions fo;
                fo.width = half;
                fo.height = H;
                fo.color[0].format = TextureFormat::RGBA16_FLOAT;
                fo.color[0].sampledAfter = true;
                fo.depth.format = TextureFormat::D32_FLOAT;
                RenderPass mp = Graphics::createRenderPass(fo);
                RenderPass rp = mp ? Graphics::createRenderPass(fo) : RenderPass();
                if (!rp) { YR_LOG("[rtshadow] half passes (%u)\n", unsigned(Graphics::lastResult())); return false; }
                mapNode = makeUnique<PassGraph>(mp);
                rayNode = makeUnique<PassGraph>(rp);
                mapNode->setPredecessor(-5, &atlasNode);
                rayNode->setPredecessor(-5, &atlasNode);   // 점광·스폿 칸은 ray query 판도 그림자 맵(여기서는 방향광 칸만 있음)
                if (!buildScatter()) { return false; }
                if (!noAccel && !accel.setScene(&scene)) { YR_LOG("[rtshadow] SceneAccelBuilder::setScene\n"); return false; }
                rayNode->setPredecessor(-6, &accel);
                if (!mapView.addTarget(mapNode.get(), 0, mapLit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[rtshadow] map addTarget\n"); return false; }
                if (!rayView.addTarget(rayNode.get(), 0, rayLit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[rtshadow] ray addTarget\n"); return false; }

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
                const Texture results[2] = { mp.colorTarget(0), rp.colorTarget(0) };
                const Texture* list[2] = { &results[0], &results[1] };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[rtshadow] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                node.setRecorder(this);
                node.setPredecessor(0, mapNode.get());
                node.setPredecessor(1, rayNode.get());
                return cascade();
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                const auto now = TimePoint::now();
                if (frame >= 2) {
                    const double ms = ((now - lastTick).seconds() * 1e3);
                    if (frame <= 3) { firstFrames[frame - 2] = ms; }
                    if (frame >= 12) { sumMs += ms; ++sumCount; }
                }
                lastTick = now;
                if (scatterDynamic) {
                    const float dx = 0.01f * float(frame & 1u ? 1 : -1);
                    for (uint32_t i = 0; i < scatterCount; ++i) {
                        const vec3 p = scatterT[i].getLocalPosition();
                        scatterT[i].setLocalPosition(vec3(p.x + dx, p.y, p.z));
                    }
                }
                if (frame < 3) { return; }
                box0T->setLocalPosition(vec3(-1.4f - 0.12f * float(frame - 2), 0.0f, 6.5f));
            }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                DrawItem d;
                d.pipeline = &blit;
                d.sets[0] = &blitSet;
                const int32_t push = int32_t(half);
                d.push = &push;
                d.pushSize = sizeof(push);
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (scatterCount || noAccel) {
                    YR_LOG("[rtshadow] measure frame %u: N %u %s %s%s, frame 1 %.2f ms, frame 2 %.2f ms, mean from 11 %.3f ms over %u, accel %llu B (tlas %llu B, capacity %u)\n",
                           frame, scatterCount, scatterDynamic ? "dynamic" : "static", scatterUnique ? "unique meshes" : "one mesh", noAccel ? " NOACCEL" : "",
                           firstFrames[0], firstFrames[1], sumCount ? sumMs / sumCount : 0.0, sumCount, (unsigned long long)accel.memorySize(),
                           (unsigned long long)(accel.topLevel() ? accel.topLevel().memorySize() : 0), accel.topLevel() ? accel.topLevel().capacity() : 0u);
                    if (noAccel) { return true; }
                }
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[rtshadow] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                auto value = [&](uint32_t x, uint32_t y, int c) -> float {
                    uint16_t h; std::memcpy(&h, p + (size_t(y) * W + x) * 8 + c * 2, 2);
                    const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                    const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                    return s ? -v : v;
                };
                uint32_t over = 0, lit = 0, firstX = 0, firstY = 0, darker = 0, brighter = 0;
                float worstAbs = 0.0f;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < half; ++x) {
                        bool bad = false, any = false;
                        float sa = 0.0f, sb = 0.0f;
                        for (int c = 0; c < 3; ++c) {
                            const float a = value(x, y, c), b = value(x + half, y, c);
                            const float tol = 0.02f + 0.03f * yr::max(std::abs(a), std::abs(b));
                            bad = bad || std::abs(a - b) > tol;
                            worstAbs = yr::max(worstAbs, std::abs(a - b));
                            any = any || b > 0.02f;
                            sa += a;
                            sb += b;
                        }
                        lit += any ? 1u : 0u;
                        if (bad) {
                            if (over++ == 0) { firstX = x; firstY = y; }
                            if (sb < sa) { ++darker; } else { ++brighter; }
                        }
                    }
                }
                const uint32_t total = half * H, allow = total / 200;
                YR_LOG("[rtshadow] frame %u: over tolerance %u of %u (allow %u, first %u,%u; ray darker %u, brighter %u), max |diff| %.4g, lit %u, accel %llu B\n",
                       frame, over, total, allow, firstX, firstY, darker, brighter, worstAbs, lit, (unsigned long long)accel.memorySize());
                return over <= allow && lit > total / 4;
            }

        private:
            static constexpr uint32_t ATLAS = 2048;
            const float splitFar = 40.0f;
            float fovY = 0.0f, zNear = 0.0f;   // 장 카메라의 값(캐스케이드)
            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, half = 0;
            bool skipped = false;
            View3D mapView, rayView, cascadeView;
            Scene3D<> scene;
            SceneAccelBuilder accel;
            Transform3D<> cascadeT;
            vec3 dirDir;
            LitPipeline mapLit, rayLit;
            LitMaterial rayMats[5];   // ray query 판(둘째 LitPipeline — 코드). 그림자 맵 판은 장의 머티리얼
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자 — 놓인 부품은 수거 때 풀 칸·애셋 참조를 놓음)
            StageTestMaterialContext materialContext;
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageSceneContext stageContext{ &scene };
            Stage stage;
            Transform3D<>* camT = nullptr;
            Transform3D<>* box0T = nullptr;   // 앞 상자(DYNAMIC, 프레임마다 옮김)
            SceneLight<>* dir = nullptr;
            Material* scatterMat = nullptr;   // 흩은 상자의 그림자 맵 판(장 box0 의 머티리얼 red)
            UniquePtr<PassGraph> mapNode, rayNode;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;
            PassGraph atlasNode{ RenderPass{} };
            ShadowAtlas atlas;
            Texture atlasTex;
            // 측정(머리말)
            uint32_t scatterCount = 0;
            bool scatterDynamic = false, scatterUnique = false, noAccel = false;
            UniquePtr<Transform3D<>[]> scatterT;
            UniquePtr<RenderItem3D<>[]> scatterItems;
            Array<Mesh> scatterMeshes;
            TimePoint lastTick;
            double firstFrames[2] = { 0, 0 }, sumMs = 0;
            uint32_t sumCount = 0;

            bool buildScatter() {
                auto env = [](const char* n) { const char* v = std::getenv(n); return v ? v : ""; };
                scatterCount = uint32_t(std::strtoul(env("YR_RTSHADOW_SCATTER"), nullptr, 10));
                scatterDynamic = std::strcmp(env("YR_RTSHADOW_MOTION"), "dynamic") == 0;
                scatterUnique = env("YR_RTSHADOW_UNIQUE")[0] == '1';
                noAccel = env("YR_RTSHADOW_NOACCEL")[0] == '1';
                if (!scatterCount) { return true; }
                scatterT = makeUnique<Transform3D<>[]>(scatterCount);
                scatterItems = makeUnique<RenderItem3D<>[]>(scatterCount);
                {
                    UploadBatch batch;
                    const uint32_t meshes = scatterUnique ? scatterCount : 1;
                    const vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1), h(0.2f, 0.2f, 0.2f);
                    const vec3 ns[6] = { X, X * -1.0f, Y, Y * -1.0f, Z, Z * -1.0f };
                    const vec3 us[6] = { Y * h.y, Z * h.z, Z * h.z, X * h.x, X * h.x, Y * h.y };
                    const vec3 vs[6] = { Z * h.z, Y * h.y, X * h.x, Z * h.z, Y * h.y, X * h.x };
                    const vec3 cs[6] = { X * h.x, X * -h.x, Y * h.y, Y * -h.y, Z * h.z, Z * -h.z };
                    for (uint32_t i = 0; i < meshes; ++i) {
                        scatterMeshes.pushBack(makeQuads(cs, us, vs, ns, 6));
                        if (!scatterMeshes.back()) { YR_LOG("[rtshadow] scatter mesh %u (%u)\n", i, unsigned(Graphics::lastResult())); return false; }
                    }
                }
                uint32_t seed = 12345u;
                auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return float(seed >> 8) / 16777216.0f; };
                for (uint32_t i = 0; i < scatterCount; ++i) {
                    RenderItem3D<>& it = scatterItems[i];
                    scatterT[i].setLocalPosition(vec3(-50.0f + 100.0f * rnd(), -0.4f + 3.0f * rnd(), -60.0f + 40.0f * rnd()));
                    scatterT[i].setLocalRotation(quat::rotation(vec3(0, 1, 0), 6.28f * rnd()));
                    it.setLocalAABB(AABB3D(vec4(-0.35f, -0.35f, -0.35f, 0), vec4(0.35f, 0.35f, 0.35f, 0)));
                    it.setMotion(scatterDynamic ? SceneMotion::DYNAMIC : SceneMotion::STATIC);
                    it.setMaterial(scatterMat);
                    it.setPassMaterial(rayLit.depthPrepass(), &rayMats[1]);
                    it.setPassMaterial(rayLit.opaque(), &rayMats[1]);
                    SceneGeometry g; g.mesh = scatterMeshes[scatterUnique ? i : 0]; g.count = 36;
                    it.setGeometry(g);
                    it.source.attachTo(&scatterT[i]);
                    scene.add(&it);
                }
                if (scatterDynamic) { scene.reserve(SceneMotion::DYNAMIC, scatterCount + 1); }
                return true;
            }

            static Mesh makeQuads(const vec3* centers, const vec3* us, const vec3* vs, const vec3* ns, int faces) {
                struct V { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                Array<V> vtx;
                Array<uint16_t> idx;
                for (int f = 0; f < faces; ++f) {
                    const vec3 c = centers[f], u = us[f], v = vs[f], n = ns[f];
                    const vec3 corner[4] = { c - u - v, c + u - v, c + u + v, c - u + v };   // (b − a) × (c − a) 가 바깥 법선
                    const uint16_t b = uint16_t(vtx.size());
                    for (int i = 0; i < 4; ++i) { vtx.pushBack({ corner[i].x, corner[i].y, corner[i].z, n.x, n.y, n.z, float(i == 1 || i == 2), float(i >= 2), 0, 0, 0, 1 }); }
                    const uint16_t q[6] = { b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3) };
                    idx.insert(idx.end(), q, q + 6);
                }
                MeshCreationOptions mo;
                mo.vertices = vtx.data(); mo.vertexCount = uint32_t(vtx.size()); mo.vertexStride = sizeof(V);
                mo.indices = idx.data(); mo.indexCount = uint32_t(idx.size()); mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }

            /// 방향광 캐스케이드 하나(아틀라스 전체).
            bool buildShadow() {
                RenderPassCreationOptions ao;
                ao.width = ATLAS; ao.height = ATLAS;
                ao.depth.format = TextureFormat::D32_FLOAT;
                ao.depth.sampledAfter = true;
                ao.depth.store = StoreOp::STORE;
                RenderPass ap = Graphics::createRenderPass(ao);
                if (!ap) { YR_LOG("[rtshadow] atlas pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                atlasNode.setPass(ap);
                atlasTex = ap.depthTarget();
                const ScenePass sk = mapLit.shadow();
                if (!atlas.setTarget(&atlasNode, 1, &sk, 1) || !atlas.addView(&cascadeView, 10, 0.0f, 0.0f, float(ATLAS), float(ATLAS))) {
                    YR_LOG("[rtshadow] shadow setup\n");
                    return false;
                }
                mapView.setShadowAtlas(&atlasTex);
                rayView.setShadowAtlas(&atlasTex);
                return true;
            }

            bool cascade() {
                CsmCascade c;
                if (!csmCascade(camT->getGlobalTransform(), fovY, float(half) / float(H), dirDir, zNear, splitFar, ATLAS, &c)) { YR_LOG("[rtshadow] csmCascade\n"); return false; }
                cascadeT.setLocalPosition(c.position);
                cascadeT.setLocalRotation(c.rotation);
                cascadeView.setProjectionMatrix(c.projection);
                ShadowSlot slot;
                slot.viewProj = c.viewProj;
                slot.rect = vec4(0.0f, 0.0f, 1.0f, 1.0f);
                slot.splitFar = splitFar;
                if (!dir->setShadow(&slot, 1, 0.03f, 0.0f)) { YR_LOG("[rtshadow] dir setShadow\n"); return false; }
                return true;
            }

            bool buildScene() {
                // 바닥·상자 넷(lighting 블록과 같은 배치, 앞 상자 box0 만 DYNAMIC)·방향광·점광·카메라는 장 파일(spec-12 J4). 그림자 맵 판
                // 머티리얼은 장(materialContext.lit = mapLit), ray query 판은 둘째 LitPipeline 이라 코드에서 만들어 setPassMaterial
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[rtshadow] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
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
                materialContext.lit = &mapLit;
                if (!assets->addLoader<StageTestMaterial>(&materialContext) || !stageContext.registerParts<StageTestMaterial>(registry)) {
                    YR_LOG("[rtshadow] stage loaders\n");
                    return false;
                }
                if (!stage.loadSync(*assets, "stages/rtshadow.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[rtshadow] stage rtshadow state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                const auto camC = stage.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                const auto boxC = stage.find(StageKey("box0")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                const auto sunC = stage.find(StageKey("sun")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
                if (!camC || !boxC || !sunC || !camC->applyTo(mapView) || !camC->applyTo(rayView)) { YR_LOG("[rtshadow] stage camera, box0 or sun\n"); return false; }
                camT = camC->transform;
                fovY = camC->fovY;
                zNear = camC->zNear;
                box0T = boxC->transform;
                dir = sunC->light;
                const StageSceneContext::Stats stats = stageContext.stats();
                if (stats.itemsRegistered != 5) { YR_LOG("[rtshadow] stage items %u\n", stats.itemsRegistered); return false; }
                struct M { vec4 base; float metal, rough; vec3 emissive; };
                const M ms[5] = {   // 장의 머티리얼과 같은 값(floor·red·gold·glow·smooth)
                    { vec4(0.7f, 0.7f, 0.65f, 1), 0.0f, 0.8f, vec3(0, 0, 0) },        // 바닥
                    { vec4(0.9f, 0.2f, 0.15f, 1), 0.0f, 0.35f, vec3(0, 0, 0) },
                    { vec4(0.95f, 0.8f, 0.4f, 1), 1.0f, 0.25f, vec3(0, 0, 0) },        // 금속
                    { vec4(0.2f, 0.5f, 0.9f, 1), 0.3f, 0.6f, vec3(0.6f, 0.3f, 0.1f) }, // 방출
                    { vec4(0.6f, 0.9f, 0.5f, 1), 0.0f, 0.1f, vec3(0, 0, 0) },          // 매끈
                };
                const char* keys[5] = { "floor", "box0", "box1", "box2", "box3" };
                LitMaterial* mapMats[5] = {};
                bool ok = true;
                for (int i = 0; i < 5; ++i) {
                    const auto ri = stage.find(StageKey(keys[i])).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
                    if (!ri || !ri->item) { YR_LOG("[rtshadow] stage item %s\n", keys[i]); return false; }
                    mapMats[i] = static_cast<LitMaterial*>(ri->item->getMaterial());
                    ok = ok && rayMats[i].create(rayLit, LitMode::SOLID) && rayMats[i].setBaseColor(ms[i].base) && rayMats[i].setMetallic(ms[i].metal)
                        && rayMats[i].setRoughness(ms[i].rough) && rayMats[i].setEmissive(ms[i].emissive);
                    ri->item->setPassMaterial(rayLit.depthPrepass(), &rayMats[i]);
                    ri->item->setPassMaterial(rayLit.opaque(), &rayMats[i]);
                }
                scatterMat = mapMats[1];
                // ray query 판 표시: 불투명만(깊이 선행·그림자·G 버퍼는 보통 판)
                if (ok && (!rayMats[0].usesRayQueryViewSet(rayLit.opaque()) || rayMats[0].usesRayQueryViewSet(rayLit.depthPrepass())
                           || mapMats[0]->usesRayQueryViewSet(mapLit.opaque()))) {
                    YR_LOG("[rtshadow] ray query view set flags\n");
                    return false;
                }
                if (!ok) { YR_LOG("[rtshadow] materials (%u)\n", unsigned(Graphics::lastResult())); return false; }
                return true;
            }
        };
    }

    GpuTestBlock* createRtShadowBlock() { return new RtShadowBlock; }
}
