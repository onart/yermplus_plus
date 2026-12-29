// devicescene 블록(spec-62 4b): 3D 빌트인이 디바이스를 되살린 뒤 앱의 손 없이 처음부터 다시 쌓는지. 노드·핸들은 끝까지 그대로 쓰고, 앱이 하는 일은
// 자기가 만든 스킨 원본 메시(고정)를 다시 채우는 것뿐입니다(Mesh::recreate).
//   장면  장 파일 room_gray80(기본 도형 yr:quad4 열)·sun_x60(방향광) + 관절 둘로 휜 스킨 사각형(방출이 초록 — 세는 데 씀, 관절 행렬은 setup 에서 한 번만).
//   노드  Skinning → SceneAccelBuilder(기하 풀) / 선행(깊이·법선·모션) → AmbientOcclusion·ProbeGI → HDR(AO·프로브 판) → TemporalAA → ToneMapper(찍음),
//         따로 LineFill(PREVIOUS, 사이클 1).
//   차례  BEFORE  SETTLE 번 돌린 그림 = 기준(그 뒤 NOISE_RUNS 번 더 돌린 그림과의 차 = 프로브 표본 잡음, 로그)
//         FIRST   잃음 → 스킨 원본을 바로 채움 → SETTLE 번 뒤의 그림이 기준과 같음
//         SECOND  잃음 → 원본을 LATE_RUNS 번 늦게 채움: 그 전에는 스킨 사각형만 없고, 채운 뒤 SETTLE 번이면 기준과 같음(BLAS·풀이 늦은 인덱스를 따라감)
//   검사  되살린 바로 뒤 기본 도형 메시가 살아 있음, 첫 실행은 AO·TAA 가 기록을 안 쓰고 둘째부터 씀, LineFill 의 첫 실행 결과가 맨 처음 첫 실행과 같음
//         (PREVIOUS 가 빈 해에서 이어가면 틀림), 그림 차 평균 ≤ 1/255·채널 차 > 8 인 픽셀 ≤ 1 %, 초록 픽셀 수, 디버그 알림 수가 처음과 같음.
//   건너뜀  프로브·광선이 없는 백엔드는 반구 환경광 판, 컴퓨트가 없으면 스킨·선 채우기도 뺌. 흉내가 없는 빌드(NDEBUG)·백엔드는 notImplemented 로 통과.
#include "yr_gputest.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_device_lost.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_ambient_occlusion.h"
#include "../../src/scene/yr_line_fill_gpu.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_probe_gi.h"
#include "../../src/scene/yr_scene.h"
#include "../../src/scene/yr_skinning.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/scene/yr_temporal.h"
#include "yr_gputest_stage_material.h"
#include "yr_gputest_stages_yrpack.h"

#include <cmath>
#include <cstring>
#include <utility>

namespace yr {
    namespace {
        constexpr uint32_t W = 256, H = 144;
        constexpr uint32_t LOSE_AT = 6;        // 틀이 찍기를 끝내고(--frames 3) 그 읽기도 받은 뒤
        constexpr Duration WAIT_LIMIT = Duration::s(5);   // 다음 일을 기다리는 한도. 화면 노드가 없어 tick 이 헛돌므로 tick 수가 아니라 시각으로
        constexpr uint32_t SETTLE = 60, NOISE_RUNS = 20, LATE_RUNS = 8;
        constexpr uint32_t FILL = 64;          // LineFill 의 한 변
        constexpr uint32_t QUADS = 10;
        constexpr float NEAR_ZERO = 1e-5f;

        struct SkinVertex { float pos[3], normal[3], uv[2], tangent[4]; uint16_t joints[4], weights[4]; };
        static_assert(sizeof(SkinVertex) == SKIN_SOURCE_STRIDE, "스킨 원본 꼴");

        class DeviceSceneBlock final : public GpuTestBlock, public DeviceListener {
        public:
            DeviceSceneBlock() : DeviceListener(0) { view.addScene(&scene); }
            ~DeviceSceneBlock() override {
                Graphics::setDeviceLostPolicy(DeviceLostPolicy::NOTIFY);
                view.setAmbientOcclusion(nullptr);
                view.setProbeGI(nullptr);
                probe.setAccel(nullptr);
                if (preNode) { view.removeTarget(preNode.get()); }
                if (hdrNode) { view.removeTarget(hdrNode.get()); }
                sunStage.unload();
                stage.unload();
            }

            bool setup(PassGraph& target) override {
                (void)target;
#ifdef NDEBUG
                GpuTest::notImplemented("device loss simulation (debug builds only)");
                step = Step::DONE;
                return true;
#else
                Graphics::setDeviceLostPolicy(DeviceLostPolicy::RECREATE);
                skinned = Skinning::supported();
                if (!skinned) { GpuTest::skipped("COMPUTE"); }
                if (Graphics::supports(GfxFeature::COMPUTE) && Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D) && Graphics::supports(GfxFeature::RAY_QUERY)) {
                    probes = true;
                }
                else { GpuTest::skipped("RAY_QUERY"); }
                if (!buildScene() || !buildPasses() || (skinned && !buildFill())) {
                    YR_LOG("[devicescene] setup: result %u reason %u\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                alertsBefore = debugAlertCount();
                waitStart = TimePoint::now();
                return true;
#endif
            }

            void onDeviceRestored() override {
                ++restored;
                runs = 0;
                for (uint32_t i = 0; i < QUADS; ++i) { expect(!detail::isLostObject(items[i]->getGeometry().mesh.get()), "the stage shape is refilled before the app is told"); }
                if (skinned) {
                    expect(detail::isLostObject(source.get()), "the skin source waits for the owner");
                    if (restored == 1) { expect(source.recreate(sourceOptions()), "Mesh::recreate of the skin source"); }
                }
            }

            void update(uint32_t frame) override {
#ifdef NDEBUG
                (void)frame;
#else
                if (step != Step::DONE && TimePoint::now() - waitStart > WAIT_LIMIT) {
                    YR_LOG("[devicescene] step %u restored %u runs %u pending %u\n", unsigned(step), restored, runs, pending);
                    expect(false, "the next step arrived in time");
                    step = Step::DONE;
                }
                if (step == Step::DONE || pending != 0) { return; }
                if (drawing) {
                    drawing = false;
                    verify();
                    if (runs == lastRun()) {
                        if (step == Step::SECOND) {
                            expect(debugAlertCount() == alertsBefore, "no debug alert through the losses");
                            step = Step::DONE;
                            return;
                        }
                        ready = true;
                    }
                }
                if (ready) {
                    if (step == Step::BEFORE && (frame < LOSE_AT || !captured)) { return; }
                    ready = false;
                    // d3d12 의 흉내는 디바이스를 떼기만 하고, 엔진은 일을 내거나 걸린 읽기를 살필 때 알아챔(vulkan·gles3 는 바로 보고)
                    Graphics::readback(image, [](const ReadbackResult&, void*) {}, nullptr);
                    if (!detail::simulateDeviceLost()) {
                        GpuTest::notImplemented("device loss simulation");
                        step = Step::DONE;
                        return;
                    }
                    step = step == Step::BEFORE ? Step::FIRST : Step::SECOND;
                    waitStart = TimePoint::now();
                    return;
                }
                if (restored != uint32_t(step)) { return; }
                draw();
#endif
            }

            bool busy() const override { return step != Step::DONE || pending != 0; }   // 걸어 둔 읽기가 이 블록을 부르므로 다 온 뒤에
            bool check(uint32_t, const ReadbackResult&) override {
                captured = true;
                return true;
            }
            bool passed() const override {
                YR_LOG("[devicescene] checks failed: %u\n", failures);
                return failures == 0;
            }

        private:
            enum class Step : uint32_t { BEFORE, FIRST, SECOND, DONE };   // 값 = 겪은 잃음 수

            void expect(bool ok, const char* what) {
                if (ok) { return; }
                ++failures;
                YR_LOG("[devicescene] step %u run %u FAILED: %s\n", unsigned(step), runs, what);
            }

            /// 이 단계의 마지막 실행 번호.
            uint32_t lastRun() const {
                if (step == Step::BEFORE) { return SETTLE + NOISE_RUNS; }
                return SETTLE + (step == Step::SECOND ? LATE_RUNS : 0);
            }

            void draw() {
                drawing = true;
                ++runs;
                waitStart = TimePoint::now();
                tone.setSource(&taa.output());   // 이번 실행이 그릴 TAA 결과(번갈아)
                const bool shot = runs == lastRun() || (step == Step::BEFORE && runs == SETTLE) || (step == Step::SECOND && runs == LATE_RUNS);
                const bool filled = skinned && runs == 1;
                pixels.clear();
                fillNow.clear();
                if (shot) { toneNode->copyColorAfter(0, image); }
                toneNode->run(uint64_t(Context::frameSN));
                if (shot) {
                    ++pending;
                    Graphics::readback(image, &DeviceSceneBlock::onImage, this);
                }
                if (filled) {
                    ++pending;
                    Graphics::readback(fill.output(), 0, FILL * FILL * 16, &DeviceSceneBlock::onFill, this);
                }
            }

            static void onImage(const ReadbackResult& r, void* user) {
                DeviceSceneBlock* self = static_cast<DeviceSceneBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != W || r.height != H) { return; }
                self->pixels.resize(size_t(W) * H * 4);
                std::memcpy(self->pixels.data(), r.data, self->pixels.size());
            }
            static void onFill(const ReadbackResult& r, void* user) {
                DeviceSceneBlock* self = static_cast<DeviceSceneBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.size < FILL * FILL * 16) { return; }
                self->fillNow.resize(size_t(FILL) * FILL * 4);
                std::memcpy(self->fillNow.data(), r.data, self->fillNow.size() * sizeof(float));
            }

            void verify() {
                if (runs <= 2) {
                    expect(ao.historyUsed() == (runs == 2), "AO starts without a history, then uses it");
                    expect(taa.historyUsed() == (runs == 2), "TAA starts without a history, then uses it");
                }
                if (skinned && runs == 1) {
                    expect(!fillNow.empty(), "the line fill is read");
                    if (step == Step::BEFORE) { fillFirst = std::move(fillNow); }
                    else if (fillNow.size() == fillFirst.size()) {
                        float worst = 0.0f;
                        for (size_t i = 0; i < fillNow.size(); ++i) {
                            const float d = std::fabs(fillNow[i] - fillFirst[i]);
                            if (!(d <= worst)) { worst = d; }   // NaN 도 잡힘
                        }
                        YR_LOG("[devicescene] step %u line fill: first run differs by %g\n", unsigned(step), double(worst));
                        expect(worst <= NEAR_ZERO, "the first line fill after the loss equals the very first one");
                    }
                }
                const bool late = step == Step::SECOND && runs == LATE_RUNS;
                if (late || runs == lastRun() || (step == Step::BEFORE && runs == SETTLE)) {
                    expect(!pixels.empty(), "the image is read");
                    if (pixels.empty()) { return; }
                    const uint32_t green = greenCount();
                    if (step == Step::BEFORE && runs == SETTLE) {
                        reference = std::move(pixels);
                        referenceGreen = green;
                        YR_LOG("[devicescene] reference: skinned pixels %u\n", green);
                        expect(!skinned || green > 300, "the skinned quad is in the image");
                        return;
                    }
                    if (late) {
                        YR_LOG("[devicescene] step %u: skinned pixels %u without the source\n", unsigned(step), green);
                        if (skinned) {
                            expect(green == 0, "nothing is skinned from a lost source");
                            expect(source.recreate(sourceOptions()), "late Mesh::recreate of the skin source");
                        }
                        return;
                    }
                    compare(green);
                }
            }

            uint32_t greenCount() const {
                uint32_t n = 0;
                for (size_t i = 0; i < pixels.size(); i += 4) { n += pixels[i + 1] > pixels[i] + 60 && pixels[i + 1] > pixels[i + 2] + 60 ? 1u : 0u; }
                return n;
            }

            void compare(uint32_t green) {
                if (reference.size() != pixels.size()) { expect(false, "there is a reference image"); return; }
                uint64_t sum = 0;
                uint32_t far = 0, worst = 0;
                for (size_t i = 0; i < pixels.size(); i += 4) {
                    uint32_t most = 0;
                    for (size_t c = 0; c < 3; ++c) {
                        const int d = int(pixels[i + c]) - int(reference[i + c]);
                        const uint32_t a = uint32_t(d < 0 ? -d : d);
                        sum += a;
                        most = a > most ? a : most;
                    }
                    far += most > 8 ? 1u : 0u;
                    worst = most > worst ? most : worst;
                }
                const double mean = double(sum) / (double(W) * H * 3);
                YR_LOG("[devicescene] step %u against the reference: mean %.3f/255, pixels over 8: %u, max %u, skinned pixels %u\n", unsigned(step), mean, far, worst, green);
                expect(mean <= 1.0 && far <= W * H / 100, "the image settles to the reference");
                expect(green + 20 >= referenceGreen && green <= referenceGreen + 20, "the skinned quad is as before");
            }

            MeshCreationOptions sourceOptions() const {
                MeshCreationOptions mo;
                mo.vertices = vertices;
                mo.vertexCount = 4;
                mo.vertexStride = SKIN_SOURCE_STRIDE;
                mo.indices = indices;
                mo.indexCount = 6;
                mo.indexSize = 2;
                mo.gpuWritable = true;
                return mo;
            }

            bool buildScene() {
                BitFlags<LitExtraKind> extra(LitExtraKind::NORMAL_MOTION_PREPASS);
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, probes ? LitIndirectMode::PROBES : LitIndirectMode::AMBIENT, extra,
                                LitScreenSpace::AMBIENT_OCCLUSION)) {
                    YR_LOG("[devicescene] LitPipeline::create\n");
                    return false;
                }
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[devicescene] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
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
                if (!assets->addLoader<StageTestMaterial>(&materialContext) || !stageContext.registerParts<StageTestMaterial>(registry)
                    || !stage.loadSync(*assets, "stages/room_gray80.yrstage", registry) || stage.failures() != 0
                    || !sunStage.loadSync(*assets, "stages/sun_x60.yrstage", registry) || sunStage.failures() != 0) {
                    YR_LOG("[devicescene] stages (failures %u %u)\n", stage.failures(), sunStage.failures());
                    return false;
                }
                const auto cam = stage.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                if (!cam || !cam->applyTo(view)) { YR_LOG("[devicescene] camera\n"); return false; }
                const char* keys[QUADS] = { "floor", "wall", "box1_top", "box1_front", "box1_left", "box1_right", "box2_top", "box2_front", "box2_left", "box2_right" };
                for (uint32_t i = 0; i < QUADS; ++i) {
                    const auto part = stage.find(StageKey(keys[i])).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
                    if (!part || !part->item) { YR_LOG("[devicescene] stage item %s\n", keys[i]); return false; }
                    items[i] = part->item;
                }
                scene.setAmbient(vec3(0.6f, 0.65f, 0.7f), vec3(0.25f, 0.2f, 0.15f));
                if (!skinned) { return true; }
                // 스킨 사각형: 아래 두 꼭짓점은 관절 0(항등), 위 둘은 관절 1(위로 0.6·앞으로 0.3)
                const float corner[4][2] = { { -0.6f, 1.0f }, { 0.6f, 1.0f }, { -0.6f, 1.4f }, { 0.6f, 1.4f } };
                for (uint32_t i = 0; i < 4; ++i) {
                    SkinVertex& v = vertices[i];
                    v = {};
                    v.pos[0] = corner[i][0]; v.pos[1] = corner[i][1]; v.pos[2] = 4.5f;
                    v.normal[2] = -1.0f;
                    v.tangent[0] = v.tangent[3] = 1.0f;
                    v.joints[0] = i < 2 ? 0 : 1;
                    v.weights[0] = 65535;
                }
                source = Graphics::createMesh(sourceOptions());
                job = source ? skinning.add(source, 4, SKIN_SOURCE_STRIDE, 6, 2, 2) : Skinning::NONE;
                const float palette[24] = { 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,
                                            1, 0, 0, 0,  0, 1, 0, 0.6f,  0, 0, 1, -0.3f };
                if (job == Skinning::NONE || !skinning.setPalette(job, palette, 2) || !skinMaterial.create(lit, LitMode::SOLID) || !skinMaterial.setDoubleSided(true)
                    || !skinMaterial.setBaseColor(vec4(0.1f, 0.3f, 0.1f, 1)) || !skinMaterial.setEmissive(vec3(0.0f, 0.6f, 0.0f))) {
                    YR_LOG("[devicescene] skinned quad\n");
                    return false;
                }
                SceneGeometry g;
                g.mesh = skinning.output(job);
                g.count = 6;
                g.deforming = true;
                skinItem.setGeometry(g);
                skinItem.setLocalAABB(AABB3D(vec4(-0.7f, 0.9f, 4.1f, 0), vec4(0.7f, 2.1f, 4.6f, 0)));
                skinItem.setMotion(SceneMotion::DYNAMIC);
                skinItem.setMaterial(&skinMaterial);
                skinItem.source.attachTo(&skinT);
                scene.add(&skinItem);
                return true;
            }

            bool buildPasses() {
                RenderPassCreationOptions po;
                po.width = W;
                po.height = H;
                po.color[0].format = TextureFormat::RG16_FLOAT;
                po.color[0].sampledAfter = true;
                po.color[1].format = TextureFormat::RG16_FLOAT;
                po.color[1].sampledAfter = true;
                po.depth.format = TextureFormat::D32_FLOAT;
                po.depth.store = StoreOp::STORE;
                po.depth.sampledAfter = true;
                RenderPass prepass = Graphics::createRenderPass(po);
                RenderPassCreationOptions ho;
                ho.width = W;
                ho.height = H;
                ho.color[0].format = TextureFormat::RGBA16_FLOAT;
                ho.color[0].sampledAfter = true;
                ho.depth.format = TextureFormat::D32_FLOAT;
                ho.depth.load = LoadOp::LOAD;
                ho.depth.store = StoreOp::STORE;
                ho.depth.sampledAfter = true;
                ho.depth.shareFrom = prepass;
                RenderPass hdr = prepass ? Graphics::createRenderPass(ho) : RenderPass();
                RenderPassCreationOptions to;
                to.width = W;
                to.height = H;
                to.color[0].format = TextureFormat::RGBA8_UNORM;
                to.color[0].copySource = true;
                RenderPass out = hdr ? Graphics::createRenderPass(to) : RenderPass();
                image = out ? Graphics::createColorCopyTarget(out, 0, CopyTargetKind::BUFFER) : CopyTarget();
                if (!image) { YR_LOG("[devicescene] passes\n"); return false; }
                preNode = makeUnique<PassGraph>(prepass);
                hdrNode = makeUnique<PassGraph>(hdr);
                taaNode = makeUnique<PassGraph>(RenderPass());
                toneNode = makeUnique<PassGraph>(out);
                const ScenePass preKind = lit.depthNormalMotionPrepass(), mainKind = lit.opaque();
                AmbientOcclusionInput in;
                in.depth = prepass.depthTarget();
                in.normal = prepass.colorTarget(0);
                in.motion = prepass.colorTarget(1);
                if (!view.addTarget(preNode.get(), 0, &preKind, 1) || !ao.create() || !ao.setInput(in)) { YR_LOG("[devicescene] prepass / AO\n"); return false; }
                view.setAmbientOcclusion(&ao);
                ao.setPredecessor(0, preNode.get());
                if (probes) {
                    accel.setGeometryAccess(SceneGeometryAccess::POOL);
                    ProbeGIInput pin;
                    pin.depth = prepass.depthTarget();
                    pin.normal = prepass.colorTarget(0);
                    pin.encoding = ProbeNormalEncoding::OCTAHEDRAL;
                    ProbeGIBudget budget;
                    budget.updateFraction = 1.0f;
                    budget.raysPerProbe = 256;
                    budget.volumeUpdateFraction = 1.0f;
                    if (!probe.create(ProbeGIOptions()) || !probe.setBudget(budget) || !accel.setScene(&scene)) { YR_LOG("[devicescene] ProbeGI / accel\n"); return false; }
                    accel.setPredecessor(1, &skinning);   // 0 은 setScene 이 씬 자리로 씀
                    view.setProbeGI(&probe);
                    if (!probe.setInput(pin) || !probe.setAccel(&accel)) { YR_LOG("[devicescene] ProbeGI input\n"); return false; }
                    probe.setPredecessor(0, preNode.get());
                    probe.setPredecessor(1, &accel);
                }
                if (!view.addTarget(hdrNode.get(), 0, &mainKind, 1)) { YR_LOG("[devicescene] addTarget\n"); return false; }
                if (skinned) { preNode->setPredecessor(3, &skinning); }
                hdrNode->setPredecessor(1, &ao);
                hdrNode->setPredecessor(2, preNode.get());
                if (probes) { hdrNode->setPredecessor(3, &probe); }
                if (!taa.create() || !taa.setView(&view) || !taa.setSources(hdr.colorTarget(0), hdr.depthTarget(), prepass.colorTarget(1), TemporalAAMotion::RG)
                    || !taa.setTarget(taaNode.get(), 0) || !taa.setRenderScale(1.0f)) {
                    YR_LOG("[devicescene] TemporalAA\n");
                    return false;
                }
                taaNode->setPredecessor(1, hdrNode.get());
                taaNode->setPredecessor(2, preNode.get());
                if (!tone.create() || !tone.setTarget(toneNode.get(), 0)) { YR_LOG("[devicescene] ToneMapper\n"); return false; }
                tone.setCurve(ToneMapCurve::NONE);
                tone.setExposure(1.0f);
                toneNode->setPredecessor(1, taaNode.get());
                return true;
            }

            bool buildFill() {
                LineFillVertex ring[24];
                for (uint32_t i = 0; i < 24; ++i) {
                    const float a = 6.2831853f * float(i) / 24.0f;
                    ring[i].x = 30.0f + 18.0f * std::cos(a);
                    ring[i].y = 34.0f + 15.0f * std::sin(a);
                    ring[i].value[0] = 0.5f + 0.4f * std::sin(3.0f * a);
                }
                LineFillLine line;
                line.count = 24;
                line.closed = true;
                LineFillInput in;
                in.width = in.height = FILL;
                in.vertices = ring;
                in.vertexCount = 24;
                in.lines = &line;
                in.lineCount = 1;
                LineFillParams params;
                params.cycles = 1;
                params.start = LineFillStart::PREVIOUS;
                if (!fill.create() || !fill.setInput(in, params)) { YR_LOG("[devicescene] LineFill\n"); return false; }
                toneNode->setPredecessor(2, &fill);
                return true;
            }

            Step step = Step::BEFORE;
            bool skinned = false, probes = false, drawing = false, ready = false, captured = false;
            uint32_t restored = 0, runs = 0, pending = 0, failures = 0, alertsBefore = 0, referenceGreen = 0;
            TimePoint waitStart;
            Array<uint8_t> pixels, reference;
            Array<float> fillNow, fillFirst;
            SkinVertex vertices[4]{};
            uint16_t indices[6] = { 0, 2, 1, 1, 2, 3 };

            Scene3D<> scene;
            View3D view;
            LitPipeline lit;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자)
            StageTestMaterialContext materialContext;
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageSceneContext stageContext{ &scene };
            Stage stage, sunStage;
            RenderItem3D<>* items[QUADS] = {};
            Mesh source;
            Skinning skinning;
            uint32_t job = Skinning::NONE;
            LitMaterial skinMaterial;
            Transform3D<> skinT;
            RenderItem3D<> skinItem;
            AmbientOcclusion ao;
            ProbeGI probe;
            SceneAccelBuilder accel;
            LineFill fill;
            UniquePtr<PassGraph> preNode, hdrNode, taaNode, toneNode;
            TemporalAA taa;
            ToneMapper tone;
            CopyTarget image;
        };
    }

    GpuTestBlock* createDeviceSceneBlock() { return new DeviceSceneBlock; }
}
