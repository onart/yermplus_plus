// screenperf 블록(spec-09c RT4g-b, Q11 측정): 화면 공간·시간 기반 노드의 기법별 GPU 시간·Hi-Z 짓기 시간·기록 메모리. 통과 기준 없는 실측입니다
// (probeperf·msaaperf 꼴). GPU 시간은 spec-29 GT 측정(노드 이름 — ao.*·ssr.*·hiz*·contact_shadow 는 노드가, prepass·main·taa 는 이 블록이 붙임).
//   장면  reproject 블록과 같은 바닥 둘(x < 0 거칠기 0, x ≥ 0 0.35)·벽·상자 둘(STATIC) + 방향광 하나(X 축 3π/4, 접촉 그림자 채널 0). 원근 카메라
//         (세로 시야 60°)가 프레임마다 x 로 0.01 씩 옮겨 가 시간 누적·재투영 길이 돕니다.
//   판    해상도 둘 1280x720·1920x1080(블록 안 선행·HDR 패스 — 블록 타깃 크기와 무관, reproject 처럼 판을 갈아 끼움).
//   구성  해상도마다 아홉(차례로 더함): 0 바탕(깊이·표면·모션 선행 + HDR 주 패스), 1 + Hi-Z(NEAREST), 2 + SSAO(반지름 0.5·걸음 4), 3 SSAO 걸음 8,
//         4 + SSR(걸음 32, history 는 ssr_fill 무늬), 5 SSR 걸음 64, 6 + 접촉 그림자(걸음 16), 7 접촉 걸음 32, 8 + TAA.
//   재기  구성마다 PHASE 프레임: 앞 WARM 은 데움(측정 읽기 지연·앞 구성 값이 빠짐), 그 뒤 프레임마다 Context::gpuProfile() 의 노드 줄 마지막 값을
//         더해 구성 안 평균(모듈의 1 초 창 평균은 앞 구성이 섞여 쓰지 않음 — 줄도 그 구성에서 켠 노드
//         이름만: 모듈은 최근 1 초 안에 돈 이름을 남겨 두어 꺼진 노드의 마지막 값이 읽힘, "pass" 는 블록 타깃). 구성 끝에 [screenperf] 줄(해상도·구성·노드·평균 ms·표본 수)과 켠
//         노드의 memorySize(TAA 는 기록 둘 = 2 × 너비 × 높이 × 8, 노드가 값을 내지 않아 블록이 셈).
//   측정 없음 장치·빌드가 못 재면(gpuProfile().reason) 그 까닭 한 줄과 메모리만 남기고 통과.
//   찍을 프레임 18 × PHASE = 2160(마지막 구성의 끝). 블록 타깃은 지운 색(그림 대조 없음 — suite noref).
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_gpu_profile.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_ambient_occlusion.h"
#include "../../src/scene/yr_screen_reflection.h"
#include "../../src/scene/yr_contact_shadow.h"
#include "../../src/scene/yr_depth_pyramid.h"
#include "../../src/scene/yr_temporal.h"
#include "subpass_full_vert_yrsh.h"
#include "ssr_fill_frag_yrsh.h"

#include <cmath>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        struct V3 {
            float x = 0, y = 0, z = 0;
            V3() = default;
            V3(float a, float b, float c) : x(a), y(b), z(c) {}
        };
        float maxf(float a, float b) { return a > b ? a : b; }
        float minf(float a, float b) { return a < b ? a : b; }

        constexpr float PI = 3.14159265358979f;
        constexpr float FOV = 60.0f * PI / 180.0f, NEAR_Z = 0.1f, FAR_Z = 100.0f;
        constexpr uint32_t QUADS = 11, CONFIGS = 9, PHASE = 120, WARM = 20, MAX_NAMES = 32;
        constexpr uint32_t SIZES[2][2] = { { 1280, 720 }, { 1920, 1080 } };
        constexpr const char* CONFIG_NAMES[CONFIGS] = { "base", "+hiz", "+ssao4", "ssao8", "+ssr32", "ssr64", "+contact16", "contact32", "+taa" };
        constexpr float BOX1[6] = { -1.5f, 0.0f, 3.0f, 0.5f, 0.6f, 4.0f }, BOX2[6] = { 1.5f, 0.0f, 5.0f, 3.0f, 1.2f, 6.0f };

        class ScreenPerfBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ScreenPerfBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(FOV, NEAR_Z, FAR_Z);
                cam.setLocalPosition(vec3(-1.0f, 1.6f, 0.0f));
            }
            ~ScreenPerfBlock() override {
                view.setAmbientOcclusion(nullptr);
                view.setScreenSpaceReflection(nullptr);
                view.setContactShadow(nullptr);
                taa.clearTarget();
                for (uint32_t p = 0; p < 2; ++p) {
                    if (phases[p].attached) {
                        view.removeTarget(phases[p].preNode.get());
                        view.removeTarget(phases[p].hdrNode.get());
                    }
                }
                if (node) { node->setRecorder(nullptr); }
                if (fillNode) { fillNode->setRecorder(nullptr); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                return o;
            }

            bool setup(PassGraph& target) override {
                node = &target;
                if (!Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)) { YR_LOG("[screenperf] RG16_FLOAT is not a color target here\n"); return false; }
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, LitExtraKind::SURFACE_MOTION_PREPASS)) {
                    YR_LOG("[screenperf] LitPipeline::create\n");
                    return false;
                }
                const float roughness[3] = { 0.0f, 0.35f, 0.8f };
                for (uint32_t i = 0; i < 3; ++i) {
                    if (!materials[i].create(lit, LitMode::SOLID) || !materials[i].setDoubleSided(true) || !materials[i].setRoughness(roughness[i])) { YR_LOG("[screenperf] material %u\n", i); return false; }
                }
                uint32_t q = 0;
                bool ok = addQuad(q++, 0, V3(-20, 0, 0.2f), V3(-20, 0, 30), V3(0, 0, 30), V3(0, 0, 0.2f), V3(0, 1, 0))
                    && addQuad(q++, 1, V3(0, 0, 0.2f), V3(0, 0, 30), V3(20, 0, 30), V3(20, 0, 0.2f), V3(0, 1, 0))
                    && addQuad(q++, 0, V3(-20, 0, 6), V3(-20, 20, 6), V3(20, 20, 6), V3(20, 0, 6), V3(0, 0, -1));
                for (int k = 0; k < 2; ++k) {
                    const float* b = k == 0 ? BOX1 : BOX2;
                    const uint32_t m = k == 0 ? 2u : 0u;
                    ok = ok && addQuad(q++, m, V3(b[0], b[4], b[2]), V3(b[0], b[4], b[5]), V3(b[3], b[4], b[5]), V3(b[3], b[4], b[2]), V3(0, 1, 0))
                        && addQuad(q++, m, V3(b[0], b[1], b[2]), V3(b[0], b[4], b[2]), V3(b[3], b[4], b[2]), V3(b[3], b[1], b[2]), V3(0, 0, -1))
                        && addQuad(q++, m, V3(b[0], b[1], b[2]), V3(b[0], b[1], b[5]), V3(b[0], b[4], b[5]), V3(b[0], b[4], b[2]), V3(-1, 0, 0))
                        && addQuad(q++, m, V3(b[3], b[1], b[2]), V3(b[3], b[4], b[2]), V3(b[3], b[4], b[5]), V3(b[3], b[1], b[5]), V3(1, 0, 0));
                }
                if (!ok || q != QUADS) { YR_LOG("[screenperf] meshes %u\n", q); return false; }
                lightT.setLocalRotation(quat::rotation(vec3(1, 0, 0), PI * 0.75f));
                light.setType(LightType::DIRECTIONAL);
                light.source.attachTo(&lightT);
                scene.addLight(&light);
                // history 무늬(SSR 이 읽음 — 비용은 지난 HDR 과 같음)
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                ShaderModuleCreationOptions fo{ ssr_fill_frag_yrsh, ssr_fill_frag_yrsh_size };
                fillFrag = vert ? Graphics::createShaderModule(fo) : ShaderModule();
                RenderPassCreationOptions ho;
                ho.width = 256;
                ho.height = 144;
                ho.color[0].format = TextureFormat::RGBA16_FLOAT;
                ho.color[0].sampledAfter = true;
                RenderPass historyPass = fillFrag ? Graphics::createRenderPass(ho) : RenderPass();
                PipelineCreationOptions fp;
                fp.vertexShader = &vert;
                fp.fragmentShader = &fillFrag;
                fp.cullMode = Culling::NONE;
                fp.targets = historyPass ? historyPass.targetLayout() : fp.targets;
                fill = historyPass ? Graphics::createPipeline(fp) : Pipeline();
                if (!fill) { YR_LOG("[screenperf] history fill (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                fillNode = makeUnique<PassGraph>(historyPass, &fillRecorder);
                fillNode->setDebugName("ssr_history_fill");
                fillRecorder.pipeline = &fill;
                historyTexture = historyPass.colorTarget(0);
                for (uint32_t p = 0; p < 2; ++p) {
                    if (!makePhase(p)) { return false; }
                }
                if (!pyramid.create(DepthPyramidReduce::NEAREST) || !ssr.create() || !ao.create() || !contact.create() || !taa.create() || !taa.setView(&view)
                    || !taa.setRenderScale(1.0f)) {
                    YR_LOG("[screenperf] node create (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                ao.setRadius(0.5f);
                taaNode = makeUnique<PassGraph>(RenderPass());
                taaNode->setDebugName("taa");
                if (!taa.setTarget(taaNode.get(), 0)) { YR_LOG("[screenperf] TemporalAA::setTarget\n"); return false; }
                ssr.setPredecessor(1, fillNode.get());
                Context::setGpuProfile(true);
                target.setRecorder(this);
                YR_LOG("[screenperf] ready: pyramid %s, %u configs x 2 sizes, %u frames each (warm %u)\n", pyramid.layout() == DepthPyramidLayout::ATLAS ? "ATLAS" : "MIPS",
                       CONFIGS, PHASE, WARM);
                return true;
            }

            void update(uint32_t frame) override {
                if (frame == 0 || failed) { return; }
                const uint32_t index = (frame - 1) / PHASE, inPhase = (frame - 1) % PHASE;
                if (index >= CONFIGS * 2) { return; }
                cam.setLocalPosition(vec3(-1.0f + 0.01f * float(frame % 200), 1.6f, 0.0f));
                const uint32_t res = index / CONFIGS, cfg = index % CONFIGS;
                if (inPhase == 0) {
                    if (cfg == 0) {
                        if (res == 1) { detach(0); }
                        if (!attach(res)) { failed = true; return; }
                    }
                    apply(cfg);
                    cfgNow = cfg;
                    nameCount = 0;
                    measured = 0;
                }
                if (inPhase >= WARM) { accumulate(); }
                if (inPhase + 1 == PHASE) { report(res, cfg); }
            }

            void record(RenderPass&) override {}

            bool check(uint32_t, const ReadbackResult&) override { return true; }

            bool passed() const override {
                YR_LOG("[screenperf] %s\n", failed ? "FAIL (setup of a phase)" : "done");
                return !failed;
            }

        private:
            struct FillRecorder final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                void record(RenderPass& pass) override {
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.count = 3;
                    pass.record(d);
                }
            };
            struct Phase {
                uint32_t w = 0, h = 0;
                bool attached = false;
                RenderPass prepass, hdrPass;
                UniquePtr<PassGraph> preNode, hdrNode;
            };

            bool makePhase(uint32_t p) {
                Phase& ph = phases[p];
                ph.w = SIZES[p][0];
                ph.h = SIZES[p][1];
                RenderPassCreationOptions po;
                po.width = ph.w;
                po.height = ph.h;
                po.color[0].format = TextureFormat::RGBA16_FLOAT;
                po.color[0].sampledAfter = true;
                po.color[1].format = TextureFormat::RG16_FLOAT;
                po.color[1].sampledAfter = true;
                po.depth.format = TextureFormat::D32_FLOAT;
                po.depth.store = StoreOp::STORE;
                po.depth.sampledAfter = true;
                ph.prepass = Graphics::createRenderPass(po);
                RenderPassCreationOptions fo;
                fo.width = ph.w;
                fo.height = ph.h;
                fo.color[0].format = TextureFormat::RGBA16_FLOAT;
                fo.color[0].sampledAfter = true;
                fo.depth.format = TextureFormat::D32_FLOAT;
                fo.depth.load = LoadOp::LOAD;
                fo.depth.store = StoreOp::STORE;
                fo.depth.sampledAfter = true;
                fo.depth.shareFrom = ph.prepass;
                ph.hdrPass = ph.prepass ? Graphics::createRenderPass(fo) : RenderPass();
                if (!ph.hdrPass) { YR_LOG("[screenperf] phase %u passes (result %u reason %u)\n", p, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                ph.preNode = makeUnique<PassGraph>(ph.prepass);
                ph.hdrNode = makeUnique<PassGraph>(ph.hdrPass);
                ph.preNode->setDebugName("prepass");
                ph.hdrNode->setDebugName("main");
                ph.hdrNode->setPredecessor(1, ph.preNode.get());
                return true;
            }

            /// 판 p 를 보기·노드 입력에 붙입니다(노드를 켜는 것은 apply).
            bool attach(uint32_t p) {
                Phase& ph = phases[p];
                const ScenePass preKind = lit.depthSurfaceMotionPrepass();
                const ScenePass mainKind = lit.opaque();
                if (!view.addTarget(ph.preNode.get(), 0, &preKind, 1) || !view.addTarget(ph.hdrNode.get(), 0, &mainKind, 1)) { YR_LOG("[screenperf] addTarget %u\n", p); return false; }
                ph.attached = true;
                if (!pyramid.setSource(ph.prepass.depthTarget())) { YR_LOG("[screenperf] pyramid setSource %u\n", p); return false; }
                pyramid.setPredecessor(0, ph.preNode.get());
                ScreenSpaceReflectionInput si;
                si.pyramid = &pyramid;
                si.surface = ph.prepass.colorTarget(0);
                si.motion = ph.prepass.colorTarget(1);
                si.history = historyTexture;
                AmbientOcclusionInput ai;
                ai.depth = ph.prepass.depthTarget();
                ai.normal = ph.prepass.colorTarget(0);
                ai.motion = ph.prepass.colorTarget(1);
                ContactShadowInput ci;
                ci.depth = ph.prepass.depthTarget();
                ci.normal = ph.prepass.colorTarget(0);
                if (!ssr.setInput(si) || !ao.setInput(ai) || !contact.setInput(ci)) { YR_LOG("[screenperf] setInput %u (result %u)\n", p, unsigned(Graphics::lastResult())); return false; }
                ssr.setPredecessor(0, &pyramid);
                ao.setPredecessor(0, ph.preNode.get());
                contact.setPredecessor(0, ph.preNode.get());
                if (!taa.setSources(ph.hdrPass.colorTarget(0), ph.hdrPass.depthTarget(), ph.prepass.colorTarget(1), TemporalAAMotion::RG)) { YR_LOG("[screenperf] taa setSources %u\n", p); return false; }
                taaNode->setPredecessor(1, ph.hdrNode.get());
                taaNode->setPredecessor(2, ph.preNode.get());
                node->setPredecessor(0, ph.hdrNode.get());
                return true;
            }

            void detach(uint32_t p) {
                Phase& ph = phases[p];
                view.removeTarget(ph.preNode.get());
                view.removeTarget(ph.hdrNode.get());
                ph.attached = false;
            }

            /// 구성 cfg 의 노드 켬·손잡이(머리말 "구성").
            void apply(uint32_t cfg) {
                view.setAmbientOcclusion(cfg >= 2 ? &ao : nullptr);
                view.setScreenSpaceReflection(cfg >= 4 ? &ssr : nullptr);
                view.setContactShadow(cfg >= 6 ? &contact : nullptr);
                ao.setStepCount(cfg >= 3 ? 8u : 4u);
                ssr.setMaxSteps(cfg >= 5 ? 64u : 32u);
                contact.setStepCount(cfg >= 7 ? 32u : 16u);
                node->setPredecessor(1, cfg >= 1 ? &pyramid : nullptr);
                node->setPredecessor(2, cfg >= 2 ? &ao : nullptr);
                node->setPredecessor(3, cfg >= 4 ? &ssr : nullptr);
                node->setPredecessor(4, cfg >= 6 ? &contact : nullptr);
                node->setPredecessor(5, cfg >= 8 ? taaNode.get() : nullptr);
                if (cfg == 8) { taa.invalidate(); }
            }

            /// 구성 cfg 에서 도는 노드 이름인가. 모듈은 최근 1 초 안에 돈 이름을 남겨 두므로(꺼진 노드의 마지막 값) 켠 노드만 셉니다.
            static bool expected(uint32_t cfg, const char* name) {
                const auto starts = [name](const char* p) { return std::strncmp(name, p, std::strlen(p)) == 0; };
                if (starts("prepass") || starts("main") || std::strcmp(name, "pass") == 0) { return true; }
                if (starts("hiz")) { return cfg >= 1; }
                if (starts("ao.")) { return cfg >= 2; }
                if (starts("ssr")) { return cfg >= 4; }
                if (starts("contact_shadow")) { return cfg >= 6; }
                if (starts("taa")) { return cfg >= 8; }
                return false;
            }

            void accumulate() {
                GpuProfile p = Context::gpuProfile();
                reason = p.reason;
                if (p.reason != GfxReason::NONE) { return; }
                ++measured;
                for (const GpuProfileEntry& e : p.entries) {
                    if (e.scope != 0 || e.samples == 0 || !expected(cfgNow, e.name)) { continue; }
                    uint32_t k = 0;
                    while (k < nameCount && std::strcmp(names[k], e.name) != 0) { ++k; }
                    if (k == nameCount) {
                        if (nameCount == MAX_NAMES) { continue; }
                        std::memcpy(names[k], e.name, sizeof(names[k]));
                        sums[k] = 0.0;
                        counts[k] = 0;
                        ++nameCount;
                    }
                    sums[k] += double(e.lastMs);
                    ++counts[k];
                }
            }

            void report(uint32_t res, uint32_t cfg) {
                const uint32_t w = SIZES[res][0], h = SIZES[res][1];
                if (reason != GfxReason::NONE) { YR_LOG("[screenperf] %ux%u %s: no GPU timing (reason %u)\n", w, h, CONFIG_NAMES[cfg], unsigned(reason)); }
                double total = 0.0;
                for (uint32_t k = 0; k < nameCount; ++k) {
                    const double ms = counts[k] ? sums[k] / double(counts[k]) : 0.0;
                    total += ms;
                    YR_LOG("[screenperf] %ux%u %-11s %-18s %8.4f ms (%u)\n", w, h, CONFIG_NAMES[cfg], names[k], ms, counts[k]);
                }
                const uint64_t taaBytes = cfg >= 8 ? uint64_t(2) * w * h * 8 : 0;
                YR_LOG("[screenperf] %ux%u %-11s total %.4f ms over %u frames; memory hiz %llu ao %llu ssr %llu contact %llu taa %llu bytes\n", w, h, CONFIG_NAMES[cfg], total,
                       measured, (unsigned long long)(cfg >= 1 ? pyramid.memorySize() : 0), (unsigned long long)(cfg >= 2 ? ao.memorySize() : 0),
                       (unsigned long long)(cfg >= 4 ? ssr.memorySize() : 0), (unsigned long long)(cfg >= 6 ? contact.memorySize() : 0), (unsigned long long)taaBytes);
            }

            bool addQuad(uint32_t i, uint32_t material, const V3& a, const V3& b, const V3& c, const V3& d, const V3& n) {
                struct Vtx { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                const V3 ps[4] = { a, b, c, d };
                Vtx vtx[4];
                float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };
                for (int k = 0; k < 4; ++k) {
                    vtx[k] = { ps[k].x, ps[k].y, ps[k].z, n.x, n.y, n.z, 0, 0, 0, 0, 0, 0 };
                    const float c3[3] = { ps[k].x, ps[k].y, ps[k].z };
                    for (int j = 0; j < 3; ++j) { lo[j] = minf(lo[j], c3[j]); hi[j] = maxf(hi[j], c3[j]); }
                }
                const uint16_t idx[6] = { 0, 1, 2, 0, 2, 3 };
                MeshCreationOptions mo;
                mo.vertices = vtx; mo.vertexCount = 4; mo.vertexStride = sizeof(Vtx);
                mo.indices = idx; mo.indexCount = 6; mo.indexSize = 2;
                meshes[i] = Graphics::createMesh(mo);
                if (!meshes[i]) { return false; }
                RenderItem3D<>& it = items[i];
                it.setLocalAABB(AABB3D(vec4(lo[0] - 0.1f, lo[1] - 0.1f, lo[2] - 0.1f, 0), vec4(hi[0] + 0.1f, hi[1] + 0.1f, hi[2] + 0.1f, 0)));
                it.setMotion(SceneMotion::STATIC);
                it.setMaterial(&materials[material]);
                SceneGeometry g; g.mesh = meshes[i]; g.count = 6;
                it.setGeometry(g);
                it.source.attachTo(&places[i]);
                scene.add(&it);
                return true;
            }

            PassGraph* node = nullptr;
            bool failed = false;
            GfxReason reason = GfxReason::NONE;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam, lightT;
            Transform3D<> places[QUADS];
            SceneLight<> light;
            LitPipeline lit;
            LitMaterial materials[3];
            Mesh meshes[QUADS];
            RenderItem3D<> items[QUADS];
            ShaderModule vert, fillFrag;
            Pipeline fill;
            UniquePtr<PassGraph> fillNode, taaNode;
            FillRecorder fillRecorder;
            Texture historyTexture;
            Phase phases[2];
            DepthPyramid pyramid;
            ScreenSpaceReflection ssr;
            AmbientOcclusion ao;
            ContactShadow contact;
            TemporalAA taa;
            char names[MAX_NAMES][64] = {};
            double sums[MAX_NAMES] = {};
            uint32_t counts[MAX_NAMES] = {}, nameCount = 0, measured = 0, cfgNow = 0;
        };
    }

    GpuTestBlock* createScreenPerfBlock() { return new ScreenPerfBlock; }
}
