// probeperf 블록(spec-09b RT3d·Q8 측정): 프로브 GI 의 손잡이별 프레임 시간·프레임당 광선 수·메모리. 통과 기준 없는 실측입니다(msaaperf 꼴).
// RAY_QUERY 가 없는 백엔드는 건너뜁니다. 해상도는 시험 틀 --size(프로브 노드도 그 크기).
//   장면  바닥(y = 0, 100 × 100, 알베도 0.6) + 작은 상자 YR_PROBEPERF_SCATTER(기본 10000)개(x ∈ [−50, 50], z ∈ [−10, 90], 메시 하나·STATIC,
//         알베도 0.7) — S3e 꼴. 원근 카메라 (0, 3, −12) 가 +Z 쪽을 봄, 방향광 하나 + 반구 환경광. 깊이 선행(얇은 법선) → ProbeGI → forward(Lit PROBES).
//   구성  read     추적 끔(setAccel(nullptr) — 게시 + 읽는 쪽 보간만)
//         surface  표면만(volumeUpdateFraction 0)
//         default  기본 손잡이
//         custom   YR_PROBEPERF_KNOBS 가 있을 때: 기본 손잡이에 "키=값,…"(tile·fraction·rays·hysteresis·vfraction·vrays·cells) — cells 는
//                  자원을 다시 만듦(ProbeGIOptions::clipmapCells)
//         추적·셰이딩·섞기(히스테리시스)의 몫은 구성 사이의 차입니다(표면 = surface − read, 부피 = default − surface). GPU 타임스탬프는 엔진에
//         없어서 벽시계입니다: 구성마다 PHASE 프레임(앞 WARM 은 빼고 셈 — 자원 만들기·부피 첫 칸 채우기), 처리량 = 구성 끝 프레임의 1×1 자기 읽기
//         콜백 시각 − WARM 뒤 첫 update 시각을 프레임 수로 나눔(GPU 몫 포함, 읽기 한 번의 지연이 덤으로 붙음).
//   찍을 프레임은 구성 수 × PHASE 뒤(예 --frames 300). 결과는 끝(passed)에 YR_LOG 로 냅니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_probe_gi.h"
#include "../../src/scene/yr_scene.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace yr {
    namespace {
        constexpr uint32_t PHASE = 60, WARM = 20;
        constexpr float PI_F = 3.14159265358979f;

        struct Vtx { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };

        class ProbePerfBlock final : public GpuTestBlock {
            struct Config {
                const char* name;
                bool tracing;
                ProbeGIBudget budget;
                ProbeGIOptions options;
                std::chrono::steady_clock::time_point start;
                double msPerFrame = 0;
                uint32_t rays = 0;
                uint64_t bytes = 0;
                bool done = false;
            };
            struct Own { ProbePerfBlock* self; uint32_t phase; };

        public:
            ~ProbePerfBlock() override {
                if (preNode) { view.removeTarget(preNode.get()); }
                if (mainNode) { view.removeTarget(mainNode.get()); }
                view.setProbeGI(nullptr);
                probe.setAccel(nullptr);
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (!Graphics::supports(GfxFeature::RAY_QUERY) || !Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D)) {
                    skipped = true;
                    YR_LOG("[probeperf] no RAY_QUERY / STORAGE_TEXTURE_3D — skipped\n");
                    return true;
                }
                const char* sc = std::getenv("YR_PROBEPERF_SCATTER");
                scatter = sc && sc[0] ? uint32_t(std::strtoul(sc, nullptr, 10)) : 10000u;
                ProbeGIOptions base;
                configs.push_back({ "read", false, ProbeGIBudget{}, base });
                ProbeGIBudget surface;
                surface.volumeUpdateFraction = 0.0f;
                configs.push_back({ "surface", true, surface, base });
                configs.push_back({ "default", true, ProbeGIBudget{}, base });
                const char* knobs = std::getenv("YR_PROBEPERF_KNOBS");
                if (knobs && knobs[0]) {
                    Config c{ "custom", true, ProbeGIBudget{}, base };
                    if (!parseKnobs(knobs, c)) { YR_LOG("[probeperf] bad YR_PROBEPERF_KNOBS \"%s\" (tile·fraction·rays·hysteresis·vfraction·vrays·cells)\n", knobs); return false; }
                    configs.push_back(c);
                }
                if (!probe.create(base)) { YR_LOG("[probeperf] ProbeGI::create (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                accel.setGeometryAccess(SceneGeometryAccess::POOL);
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::PROBES)) {
                    YR_LOG("[probeperf] LitPipeline PROBES (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                if (!buildScene() || !buildPasses()) { return false; }
                own.resize(configs.size());
                YR_LOG("[probeperf] %ux%u, %u boxes, configs %zu (capture after frame %zu)\n", W, H, scatter, configs.size(), configs.size() * PHASE);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped || frame == 0) { return; }
                const auto now = std::chrono::steady_clock::now();
                const uint32_t n = uint32_t(configs.size());
                const uint32_t p = (frame - 1) / PHASE, in = (frame - 1) % PHASE;
                if (in == 0 && p < n) {
                    Config& c = configs[p];
                    if (!probe.create(c.options) || !probe.setBudget(c.budget) || !probe.setAccel(c.tracing ? &accel : nullptr)) {
                        YR_LOG("[probeperf] config %s: create / budget / accel failed\n", c.name);
                        failed = true;
                    }
                }
                if (in == WARM && p < n) { configs[p].start = now; }
                if (in == PHASE - 1 && p < n) {
                    configs[p].rays = probe.rayCount();
                    configs[p].bytes = probe.memorySize();
                    mainNode->copyColorAfter(0, tiny, 0, 0);
                }
                if (in == 0 && p > 0 && p <= n) {
                    own[p - 1] = { this, p - 1 };
                    ++pending;
                    Graphics::readback(tiny, onOwn, &own[p - 1]);
                }
            }

            bool check(uint32_t frame, const ReadbackResult&) override {
                if (skipped) { return true; }
                if (frame <= configs.size() * PHASE) { YR_LOG("[probeperf] capture frame must be after %zu (got %u)\n", configs.size() * PHASE, frame); return false; }
                return true;
            }
            bool busy() const override { return pending > 0; }
            bool passed() const override {
                if (skipped) { return true; }
                YR_LOG("[probeperf] %s %ux%u %u boxes  config  ms/frame  rays/frame  probe MB  accel MB\n", backendName(), W, H, scatter);
                bool all = true;
                for (const Config& c : configs) {
                    YR_LOG("[probeperf] %-8s  %8.3f  %10u  %8.2f  %8.2f\n", c.name, c.msPerFrame, c.rays, double(c.bytes) / (1024.0 * 1024.0),
                           double(accel.memorySize()) / (1024.0 * 1024.0));
                    all = all && c.done;
                }
                if (configs.size() >= 3) {
                    YR_LOG("[probeperf] surface trace+shade %.3f ms, volume %.3f ms (differences)\n", configs[1].msPerFrame - configs[0].msPerFrame,
                           configs[2].msPerFrame - configs[1].msPerFrame);
                }
                return !failed && all;
            }

        private:
            static void onOwn(const ReadbackResult& r, void* user) {
                Own* o = static_cast<Own*>(user);
                ProbePerfBlock* self = o->self;
                --self->pending;
                Config& c = self->configs[o->phase];
                if (r.result != GfxResult::OK) { self->failed = true; return; }
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c.start).count();
                c.msPerFrame = ms / double(PHASE - WARM);
                c.done = true;
            }

            static bool parseKnobs(const char* text, Config& c) {
                std::string s(text);
                size_t at = 0;
                while (at < s.size()) {
                    size_t end = s.find(',', at);
                    if (end == std::string::npos) { end = s.size(); }
                    const std::string kv = s.substr(at, end - at);
                    const size_t eq = kv.find('=');
                    if (eq == std::string::npos) { return false; }
                    const std::string k = kv.substr(0, eq);
                    const double v = std::atof(kv.c_str() + eq + 1);
                    if (k == "tile") { c.budget.tileSize = uint32_t(v); }
                    else if (k == "fraction") { c.budget.updateFraction = float(v); }
                    else if (k == "rays") { c.budget.raysPerProbe = uint32_t(v); }
                    else if (k == "hysteresis") { c.budget.hysteresis = float(v); }
                    else if (k == "vfraction") { c.budget.volumeUpdateFraction = float(v); }
                    else if (k == "vrays") { c.budget.volumeRaysPerCell = uint32_t(v); }
                    else if (k == "cells") { c.options.clipmapCells = uint32_t(v); }
                    else { return false; }
                    at = end + 1;
                }
                return true;
            }

            static Mesh makeBox(float h) {
                std::vector<Vtx> vtx;
                std::vector<uint16_t> idx;
                for (int f = 0; f < 6; ++f) {
                    const int a = f / 2;
                    const float sgn = (f & 1) ? -1.0f : 1.0f;
                    float n[3] = { 0, 0, 0 }, u[3] = { 0, 0, 0 }, v[3] = { 0, 0, 0 };
                    n[a] = sgn;
                    u[(a + 1) % 3] = h;
                    v[(a + 2) % 3] = h * sgn;   // (b − a) × (c − a) 가 바깥
                    const uint16_t b = uint16_t(vtx.size());
                    const float su[4] = { -1, 1, 1, -1 }, sv[4] = { -1, -1, 1, 1 };
                    for (int i = 0; i < 4; ++i) {
                        Vtx q{};
                        q.px = n[0] * h + su[i] * u[0] + sv[i] * v[0];
                        q.py = n[1] * h + su[i] * u[1] + sv[i] * v[1];
                        q.pz = n[2] * h + su[i] * u[2] + sv[i] * v[2];
                        q.nx = n[0]; q.ny = n[1]; q.nz = n[2];
                        q.tw = 1;
                        vtx.push_back(q);
                    }
                    const uint16_t qi[6] = { b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3) };
                    idx.insert(idx.end(), qi, qi + 6);
                }
                MeshCreationOptions mo;
                mo.vertices = vtx.data(); mo.vertexCount = uint32_t(vtx.size()); mo.vertexStride = sizeof(Vtx);
                mo.indices = idx.data(); mo.indexCount = uint32_t(idx.size()); mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }

            bool buildScene() {
                {
                    UploadBatch batch;
                    const Vtx fv[4] = {
                        { -50, 0, -50, 0, 1, 0, 0, 0, 0, 0, 0, 1 }, { -50, 0, 50, 0, 1, 0, 0, 1, 0, 0, 0, 1 },
                        { 50, 0, -50, 0, 1, 0, 1, 0, 0, 0, 0, 1 }, { 50, 0, 50, 0, 1, 0, 1, 1, 0, 0, 0, 1 },
                    };
                    const uint16_t fi[6] = { 0, 1, 2, 2, 1, 3 };
                    MeshCreationOptions mc;
                    mc.vertices = fv; mc.vertexCount = 4; mc.vertexStride = sizeof(Vtx);
                    mc.indices = fi; mc.indexCount = 6; mc.indexSize = 2;
                    floorMesh = Graphics::createMesh(mc);
                    boxMesh = makeBox(0.3f);
                }
                if (!floorMesh || !boxMesh) { YR_LOG("[probeperf] meshes\n"); return false; }
                mats[0].create(lit, LitMode::SOLID);
                mats[0].setBaseColor(vec4(0.6f, 0.6f, 0.6f, 1));
                mats[1].create(lit, LitMode::SOLID);
                mats[1].setBaseColor(vec4(0.7f, 0.5f, 0.3f, 1));
                floorItem.setLocalAABB(AABB3D(vec4(-50, -0.01f, -50, 0), vec4(50, 0.01f, 50, 0)));
                floorItem.setMaterial(&mats[0]);
                floorItem.setRepresentativeColor(vec3(0.6f, 0.6f, 0.6f), vec3(0, 0, 0));
                SceneGeometry g; g.mesh = floorMesh; g.count = 6;
                floorItem.setGeometry(g);
                floorItem.source.attachTo(&floorT);
                scene.add(&floorItem);
                boxT = std::make_unique<Transform3D<>[]>(scatter);
                boxes = std::make_unique<RenderItem3D<>[]>(scatter);
                uint32_t seed = 12345u;
                auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return float(seed >> 8) / 16777216.0f; };
                for (uint32_t i = 0; i < scatter; ++i) {
                    boxT[i].setLocalPosition(vec3(-50.0f + 100.0f * rnd(), 0.3f, -10.0f + 100.0f * rnd()));
                    boxT[i].setLocalRotation(quat::rotation(vec3(0, 1, 0), 6.28f * rnd()));
                    RenderItem3D<>& it = boxes[i];
                    it.setLocalAABB(AABB3D(vec4(-0.45f, -0.45f, -0.45f, 0), vec4(0.45f, 0.45f, 0.45f, 0)));
                    it.setMaterial(&mats[1]);
                    it.setRepresentativeColor(vec3(0.7f, 0.5f, 0.3f), vec3(0, 0, 0));
                    SceneGeometry bg; bg.mesh = boxMesh; bg.count = 36;
                    it.setGeometry(bg);
                    it.source.attachTo(&boxT[i]);
                    scene.add(&it);
                }
                scene.setAmbient(vec3(0.3f, 0.35f, 0.4f), vec3(0.1f, 0.1f, 0.1f));
                lightT.setLocalRotation(quat::rotation(vec3(1, 0, 0), 0.35f * PI_F));
                light.setType(LightType::DIRECTIONAL);
                light.setIntensity(3.0f);
                light.setColor(vec3(1, 1, 1));
                light.source.attachTo(&lightT);
                scene.addLight(&light);
                cam.setLocalPosition(vec3(0, 3.0f, -12.0f));
                cam.setLocalRotation(quat::rotation(vec3(1, 0, 0), 0.2f));
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(1.0f, 0.1f, 200.0f);
                if (!accel.setScene(&scene)) { YR_LOG("[probeperf] SceneAccelBuilder::setScene\n"); return false; }
                return true;
            }

            bool buildPasses() {
                RenderPassCreationOptions pre;
                pre.width = W;
                pre.height = H;
                pre.color[0].format = TextureFormat::RG16_FLOAT;
                pre.color[0].sampledAfter = true;
                pre.depth.format = TextureFormat::D32_FLOAT;
                pre.depth.store = StoreOp::STORE;
                pre.depth.sampledAfter = true;
                RenderPass prePass = Graphics::createRenderPass(pre);
                RenderPassCreationOptions mo;
                mo.width = W;
                mo.height = H;
                mo.color[0].format = TextureFormat::RGBA16_FLOAT;
                mo.color[0].copySource = true;
                mo.depth.format = TextureFormat::D32_FLOAT;
                mo.depth.load = LoadOp::LOAD;
                mo.depth.shareFrom = prePass;
                RenderPass mainPass = prePass ? Graphics::createRenderPass(mo) : RenderPass();
                if (!mainPass) { YR_LOG("[probeperf] passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                tiny = Graphics::createColorCopyTarget(mainPass, 0, CopyTargetKind::BUFFER, 1, 1);
                if (!tiny) { YR_LOG("[probeperf] copy target\n"); return false; }
                preNode = std::make_unique<PassGraph>(prePass);
                mainNode = std::make_unique<PassGraph>(mainPass);
                view.setProbeGI(&probe);
                ProbeGIInput in;
                in.depth = prePass.depthTarget();
                in.normal = prePass.colorTarget(0);
                in.encoding = ProbeNormalEncoding::OCTAHEDRAL;
                if (!probe.setInput(in)) { YR_LOG("[probeperf] setInput\n"); return false; }
                const ScenePass preKind = lit.depthNormalPrepass(), mainKind = lit.opaque();
                if (!view.addTarget(preNode.get(), 0, &preKind, 1) || !view.addTarget(mainNode.get(), 0, &mainKind, 1)) {
                    YR_LOG("[probeperf] view addTarget\n");
                    return false;
                }
                probe.setPredecessor(0, preNode.get());
                probe.setPredecessor(1, &accel);
                mainNode->setPredecessor(1, &probe);
                target->setPredecessor(1, mainNode.get());   // 찍는 패스는 비움(블록 타깃 색은 지움 값)
                return true;
            }

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, scatter = 0, pending = 0;
            bool skipped = false, failed = false;
            std::vector<Config> configs;
            std::vector<Own> own;
            Scene3D<> scene;
            View3D view;
            Transform3D<> cam, floorT, lightT;
            std::unique_ptr<Transform3D<>[]> boxT;
            std::unique_ptr<RenderItem3D<>[]> boxes;
            RenderItem3D<> floorItem;
            SceneLight<> light;
            Mesh floorMesh, boxMesh;
            LitPipeline lit;
            LitMaterial mats[2];
            ProbeGI probe;
            SceneAccelBuilder accel;
            std::unique_ptr<PassGraph> preNode, mainNode;
            CopyTarget tiny;
        };
    }

    GpuTestBlock* createProbePerfBlock() { return new ProbePerfBlock; }
}
