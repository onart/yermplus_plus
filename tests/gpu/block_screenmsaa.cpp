// screenmsaa 블록(spec-09c RT4g-a, Q13): 화면 공간 노드(DepthPyramid·ScreenSpaceReflection·AmbientOcclusion·ContactShadow)가 MSAA 선행의 G9b resolve
// 결과를 입력으로 받아 표본 1 선행과 같은 그림을 내는지 봅니다. 크기 256x144, 찍는 프레임 5.
//   장면  ssr 블록과 같은 바닥 둘·벽·상자 둘(STATIC), 카메라 멈춤(눈 (0, 1.6, 0), +Z, 세로 시야 60°), 방향광 하나(X 축 3π/4 — 접촉 그림자 채널 0, 손잡이는 contactshadow 블록과 같은 길이 0.5·걸음 16·두께 0.2·띄움 0.01).
//   두 보기 같은 씬·카메라를 보는 보기 둘:
//           M  표본 4 선행(깊이·표면·모션 — 색 resolve SAMPLE_ZERO, 깊이 resolve SAMPLE_ZERO + keepSamples) → 깊이만 이어받는 패스(shareFrom·LOAD,
//              깊이 resolve FARTHEST — 그리지 않음). DepthPyramid(NEAREST) 원본 = FARTHEST 결과(Q13), AO·접촉 그림자 깊이 = SAMPLE_ZERO 결과,
//              표면·모션·법선 = 표본 0 꼴 색 결과.
//           1  같은 구성의 표본 1 선행 → 같은 노드 넷.
//         SSR history 는 ssr_fill.frag 픽셀 번호 무늬(둘이 같은 것). 결과는 찍는 패스 여섯(ssao_show·ssaolit_blit)으로 읽음, 블록 타깃은 M 의 AO.
//   기준  프레임 4 결과(멈춘 장면 — AO·SSR 누적이 둘 다 같은 잡음 번호로 돎)를 표본 1 선행의 깊이·표면으로 고른 안쪽 픽셀(±2 이웃이 모두 그려졌고
//         법선이 같고 깊이가 5 % 안)에서 견줍니다(표본 0 은 픽셀 가운데에서 비켜 있어 값이 조금 다름 — 차를 받음):
//           AO      M 과 1 의 3 × 3 이웃 가운데 가장 가까운 값의 차 > 4/255 인 안쪽 픽셀 ≤ 1 %, 평균 ≤ 1/255(표본 0 이 (−0.125, −0.375) 픽셀
//                   비켜 있어 가림 무늬가 픽셀 안쪽만큼 옮겨짐). 뜻: 1 의 가림 < 0.8 인 안쪽 픽셀 ≥ 100.
//           SSR     둘 다 a ≥ 0.95 인 안쪽 픽셀에서 rgb / a 자리 차 ≤ 1.5 픽셀 ≥ 95 %, a 차 ≤ 0.05 ≥ 95 %. 뜻: 그런 픽셀 ≥ 500.
//           접촉    채널 0 이 다른 안쪽 픽셀 ≤ 1 %. 뜻: 1 의 가림(0) ≥ 40.
//   빠짐  장치가 GfxFeature::DEPTH_RESOLVE_MODES·COLOR_RESOLVE_SAMPLE_ZERO 를 못 하면(GLES 3.0·WebGL2) GpuTest::skipped 로 알리고 통과(그림 비교 안 함).
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_ambient_occlusion.h"
#include "../../src/scene/yr_screen_reflection.h"
#include "../../src/scene/yr_contact_shadow.h"
#include "../../src/scene/yr_depth_pyramid.h"
#include "subpass_full_vert_yrsh.h"
#include "ssaolit_blit_frag_yrsh.h"
#include "ssao_show_frag_yrsh.h"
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
        constexpr float FOV = 60.0f * PI / 180.0f, NEAR_Z = 0.1f, FAR_Z = 100.0f, EYE_Y = 1.6f;
        constexpr uint32_t QUADS = 11, SAMPLES = 4, COPY_FRAME = 4, CAPTURE = 5;
        constexpr float BOX1[6] = { -1.5f, 0.0f, 3.0f, 0.5f, 0.6f, 4.0f }, BOX2[6] = { 1.5f, 0.0f, 5.0f, 3.0f, 1.2f, 6.0f };
        /// 결과 번호(찍는 패스·읽기): 0 AO, 1 SSR, 2 접촉.
        constexpr uint32_t OUTPUTS = 3;

        class ScreenMsaaBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ScreenMsaaBlock() {
                for (uint32_t v = 0; v < 2; ++v) {
                    lanes[v].view.addScene(&scene);
                    lanes[v].view.camera.attachTo(&cam);
                    lanes[v].view.setPerspective(FOV, NEAR_Z, FAR_Z);
                }
                cam.setLocalPosition(vec3(0.0f, EYE_Y, 0.0f));
            }
            ~ScreenMsaaBlock() override {
                for (uint32_t v = 0; v < 2; ++v) {
                    Lane& l = lanes[v];
                    l.view.setAmbientOcclusion(nullptr);
                    l.view.setScreenSpaceReflection(nullptr);
                    l.view.setContactShadow(nullptr);
                    if (l.preNode) { l.view.removeTarget(l.preNode.get()); }
                    for (uint32_t k = 0; k < OUTPUTS; ++k) { if (l.showNodes[k]) { l.showNodes[k]->setRecorder(nullptr); } }
                    if (l.farNode) { l.farNode->setRecorder(nullptr); }
                }
                if (node) { node->setRecorder(nullptr); }
                if (fillNode) { fillNode->setRecorder(nullptr); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA16_FLOAT;
                return o;
            }

            bool setup(PassGraph& target) override {
                node = &target;
                W = target.getPass().width();
                H = target.getPass().height();
                if (W != 256 || H != 144) { YR_LOG("[screenmsaa] size must be 256x144\n"); return false; }
                if (!Graphics::supports(GfxFeature::DEPTH_RESOLVE_MODES) || !Graphics::supports(GfxFeature::COLOR_RESOLVE_SAMPLE_ZERO)) {
                    YR_LOG("[screenmsaa] no depth resolve modes / color SAMPLE_ZERO resolve here — skipped\n");
                    GpuTest::skipped("DEPTH_RESOLVE_MODES·COLOR_RESOLVE_SAMPLE_ZERO");
                    skipped = true;
                    target.setRecorder(this);
                    return true;
                }
                if (!Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)) { YR_LOG("[screenmsaa] RG16_FLOAT is not a color target here\n"); return false; }
                if (!lit.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, LitIndirectMode::AMBIENT, LitExtraKind::SURFACE_MOTION_PREPASS)) {
                    YR_LOG("[screenmsaa] LitPipeline::create\n");
                    return false;
                }
                const float roughness[3] = { 0.0f, 0.35f, 0.8f };
                for (uint32_t i = 0; i < 3; ++i) {
                    if (!materials[i].create(lit, LitMode::SOLID) || !materials[i].setDoubleSided(true) || !materials[i].setRoughness(roughness[i])) { YR_LOG("[screenmsaa] material %u\n", i); return false; }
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
                if (!ok || q != QUADS) { YR_LOG("[screenmsaa] meshes %u\n", q); return false; }
                lightT.setLocalRotation(quat::rotation(vec3(1, 0, 0), PI * 0.75f));
                light.setType(LightType::DIRECTIONAL);
                light.source.attachTo(&lightT);
                scene.addLight(&light);
                // 셰이더·샘플러·history 무늬
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                ShaderModuleCreationOptions bo{ ssaolit_blit_frag_yrsh, ssaolit_blit_frag_yrsh_size };
                blitFrag = vert ? Graphics::createShaderModule(bo) : ShaderModule();
                ShaderModuleCreationOptions aoo{ ssao_show_frag_yrsh, ssao_show_frag_yrsh_size };
                aoFrag = blitFrag ? Graphics::createShaderModule(aoo) : ShaderModule();
                ShaderModuleCreationOptions fo{ ssr_fill_frag_yrsh, ssr_fill_frag_yrsh_size };
                fillFrag = aoFrag ? Graphics::createShaderModule(fo) : ShaderModule();
                SamplerCreationOptions sa;
                sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
                pointSampler = fillFrag ? Graphics::createSampler(sa) : Sampler();
                RenderPassCreationOptions ho;
                ho.width = W;
                ho.height = H;
                ho.color[0].format = TextureFormat::RGBA16_FLOAT;
                ho.color[0].sampledAfter = true;
                RenderPass historyPass = pointSampler ? Graphics::createRenderPass(ho) : RenderPass();
                fill = historyPass ? makePipeline(fillFrag, historyPass) : Pipeline();
                if (!fill) { YR_LOG("[screenmsaa] shaders / history (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                fillNode = makeUnique<PassGraph>(historyPass, &fillRecorder);
                fillRecorder.pipeline = &fill;
                historyTexture = historyPass.colorTarget(0);
                for (uint32_t v = 0; v < 2; ++v) {
                    if (!makeLane(v, v == 0 ? SAMPLES : 1u)) { return false; }
                }
                blockShow = makePipeline(aoFrag, target.getPass());
                blockSet = blockShow ? makeSet(aoFrag, lanes[0].ao.output()) : ShaderResourceSet();
                if (!blockSet) { YR_LOG("[screenmsaa] block show\n"); return false; }
                for (uint32_t v = 0; v < 2; ++v) for (uint32_t k = 0; k < OUTPUTS; ++k) { target.setPredecessor(int(v * OUTPUTS + k), lanes[v].showNodes[k].get()); }
                target.setRecorder(this);
                YR_LOG("[screenmsaa] ready: %u samples, pyramid %s\n", SAMPLES, lanes[0].pyramid.layout() == DepthPyramidLayout::ATLAS ? "ATLAS" : "MIPS");
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                if (frame == COPY_FRAME) {
                    for (uint32_t v = 0; v < 2; ++v) for (uint32_t k = 0; k < OUTPUTS; ++k) { lanes[v].showNodes[k]->copyColorAfter(0, lanes[v].copies[k]); }
                    lanes[1].preNode->copyDepthAfter(depthCopy);
                    lanes[1].preNode->copyColorAfter(0, surfaceCopy);
                }
                if (frame == COPY_FRAME + 1) {
                    pending = 2 * OUTPUTS + 2;
                    for (uint32_t v = 0; v < 2; ++v) for (uint32_t k = 0; k < OUTPUTS; ++k) {
                        readers[v * OUTPUTS + k] = { this, v, k };
                        Graphics::readback(lanes[v].copies[k], onOutput, &readers[v * OUTPUTS + k]);
                    }
                    Graphics::readback(depthCopy, onDepth, this);
                    Graphics::readback(surfaceCopy, onSurface, this);
                }
            }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                DrawItem d;
                d.pipeline = &blockShow;
                d.sets[0] = &blockSet;
                d.count = 3;
                pass.record(d);
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[screenmsaa] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                return true;
            }

            bool busy() const override { return pending > 0; }

            bool passed() const override {
                if (skipped) { return true; }
                for (uint32_t v = 0; v < 2; ++v) for (uint32_t k = 0; k < OUTPUTS; ++k) {
                    if (out[v][k].size() != size_t(W) * H * 4) { YR_LOG("[screenmsaa] readback missing (%u, %u)\n", v, k); return false; }
                }
                if (depth.size() != size_t(W) * H || surface.size() != size_t(W) * H * 4) { YR_LOG("[screenmsaa] depth/surface missing\n"); return false; }
                // 안쪽 픽셀(머리말 "기준")
                Array<uint8_t> inner(size_t(W) * H);
                uint32_t innerCount = 0;
                for (int y = 0; y < int(H); ++y) for (int x = 0; x < int(W); ++x) {
                    const size_t i = size_t(y) * W + uint32_t(x);
                    inner[i] = 0;
                    const float d = depth[i];
                    if (!(d > 0.0f) || x < 2 || y < 2 || x + 2 >= int(W) || y + 2 >= int(H)) { continue; }
                    bool in = true;
                    for (int dy = -2; dy <= 2 && in; ++dy) for (int dx = -2; dx <= 2 && in; ++dx) {
                        const size_t j = size_t(y + dy) * W + uint32_t(x + dx);
                        in = depth[j] > 0.0f && std::fabs(depth[j] - d) <= 0.05f * d && std::fabs(surface[j * 4] - surface[i * 4]) < 1e-3f
                            && std::fabs(surface[j * 4 + 1] - surface[i * 4 + 1]) < 1e-3f;
                    }
                    if (in) { inner[i] = 1; ++innerCount; }
                }
                // AO
                uint32_t aoBad = 0, aoDark = 0;
                double aoSum = 0.0;
                float aoWorst = 0.0f;
                // SSR
                uint32_t ssrBoth = 0, ssrPos = 0, ssrConf = 0;
                float ssrWorst = 0.0f;
                // 접촉
                uint32_t cBad = 0, cShadow = 0;
                for (size_t i = 0; i < size_t(W) * H; ++i) {
                    if (!inner[i]) { continue; }
                    const float am = out[0][0][i * 4], a1 = out[1][0][i * 4];
                    float e = 1.0f;   // 표본 0 이 가운데에서 비켜 있어 무늬가 픽셀 안쪽만큼 옮겨짐 — 1 의 3 × 3 이웃 가운데 가장 가까운 값과 견줌
                    for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                        e = minf(e, std::fabs(am - out[1][0][(i + size_t(int64_t(dy) * W + dx)) * 4]));
                    }
                    aoSum += e;
                    aoWorst = maxf(aoWorst, e);
                    if (e > 4.0f / 255.0f) { ++aoBad; }
                    if (a1 < 0.8f) { ++aoDark; }
                    const float* sm = &out[0][1][i * 4];
                    const float* s1 = &out[1][1][i * 4];
                    if (sm[3] >= 0.95f && s1[3] >= 0.95f) {
                        ++ssrBoth;
                        const float dx = std::fabs(sm[0] / sm[3] - s1[0] / s1[3]) * float(W), dy = std::fabs(sm[1] / sm[3] - s1[1] / s1[3]) * float(H);
                        ssrWorst = maxf(ssrWorst, maxf(dx, dy));
                        if (dx <= 1.5f && dy <= 1.5f) { ++ssrPos; }
                        if (std::fabs(sm[3] - s1[3]) <= 0.05f) { ++ssrConf; }
                    }
                    const float cm = out[0][2][i * 4], c1 = out[1][2][i * 4];
                    if (c1 == 0.0f) { ++cShadow; }
                    if (cm != c1) { ++cBad; }
                }
                const float aoMean = innerCount ? float(aoSum / innerCount) : 1.0f;
                const bool aoOk = aoBad * 100 <= innerCount && aoMean <= 1.0f / 255.0f && aoDark >= 100;
                const bool ssrOk = ssrBoth >= 500 && ssrPos * 100 >= ssrBoth * 95 && ssrConf * 100 >= ssrBoth * 95;
                const bool cOk = cBad * 100 <= innerCount && cShadow >= 40;
                const bool ok = innerCount > W * H / 3 && aoOk && ssrOk && cOk && metaOk;
                YR_LOG("[screenmsaa] inner %u px; AO over 4/255 %u (max %.4f, mean %.5f, dark %u) %s; SSR both %u, within 1.5 px %u (worst %.2f), conf %u %s; "
                       "contact differ %u (shadow %u) %s; meta %s — %s\n", innerCount, aoBad, aoWorst, aoMean, aoDark, aoOk ? "ok" : "FAIL", ssrBoth, ssrPos, ssrWorst,
                       ssrConf, ssrOk ? "ok" : "FAIL", cBad, cShadow, cOk ? "ok" : "FAIL", metaOk ? "ok" : "WRONG", ok ? "ok" : "FAIL");
                return ok;
            }

        private:
            struct FillRecorder final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                void record(RenderPass& pass) override {
                    if (!pipeline) { return; }
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.count = 3;
                    pass.record(d);
                }
            };
            struct ShowRecorder final : PassRecorder {
                const Pipeline* pipeline = nullptr;
                const ShaderResourceSet* set = nullptr;
                void record(RenderPass& pass) override {
                    DrawItem d;
                    d.pipeline = pipeline;
                    d.sets[0] = set;
                    d.count = 3;
                    pass.record(d);
                }
            };
            struct Reader { ScreenMsaaBlock* self; uint32_t lane, output; };
            /// 보기 하나(표본 수 하나)의 선행·노드·찍는 패스.
            struct Lane {
                View3D view;
                RenderPass prepass, farPass;
                UniquePtr<PassGraph> preNode, farNode;
                FillRecorder farRecorder;   // 그리지 않음(깊이만 이어받아 FARTHEST 로 resolve)
                DepthPyramid pyramid;
                ScreenSpaceReflection ssr;
                AmbientOcclusion ao;
                ContactShadow contact;
                RenderPass showPasses[OUTPUTS];
                UniquePtr<PassGraph> showNodes[OUTPUTS];
                Pipeline shows[OUTPUTS];
                ShaderResourceSet sets[OUTPUTS];
                ShowRecorder recorders[OUTPUTS];
                CopyTarget copies[OUTPUTS];
            };

            Pipeline makePipeline(const ShaderModule& frag, const RenderPass& pass) {
                PipelineCreationOptions sp;
                sp.vertexShader = &vert;
                sp.fragmentShader = &frag;
                sp.cullMode = Culling::NONE;
                sp.depthStencil.depthTest = false;
                sp.depthStencil.depthWrite = false;
                sp.targets = pass.targetLayout();
                return Graphics::createPipeline(sp);
            }

            ShaderResourceSet makeSet(const ShaderModule& frag, const Texture& tex) {
                const Texture* ts[1] = { &tex };
                const Sampler* ss[1] = { &pointSampler };
                ShaderResourceSetCreationOptions s;
                s.shader = &frag;
                s.set = 0;
                s.textures = ts;
                s.textureCount = 1;
                s.samplers = ss;
                s.samplerCount = 1;
                return Graphics::createShaderResourceSet(s);
            }

            bool makeLane(uint32_t v, uint32_t samples) {
                Lane& l = lanes[v];
                RenderPassCreationOptions po;
                po.width = W;
                po.height = H;
                po.sampleCount = samples;
                po.color[0].format = TextureFormat::RGBA16_FLOAT;
                po.color[0].sampledAfter = true;
                po.color[0].copySource = true;
                po.color[0].resolve = ColorResolve::SAMPLE_ZERO;
                po.color[1].format = TextureFormat::RG16_FLOAT;
                po.color[1].sampledAfter = true;
                po.color[1].resolve = ColorResolve::SAMPLE_ZERO;
                po.depth.format = TextureFormat::D32_FLOAT;
                po.depth.store = StoreOp::STORE;
                po.depth.sampledAfter = true;
                po.depth.copySource = true;
                po.depth.resolve = DepthResolve::SAMPLE_ZERO;
                po.depth.keepSamples = samples > 1;
                l.prepass = Graphics::createRenderPass(po);
                if (!l.prepass) { YR_LOG("[screenmsaa] lane %u prepass (result %u reason %u)\n", v, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                l.preNode = makeUnique<PassGraph>(l.prepass);
                const ScenePass kind = lit.depthSurfaceMotionPrepass();
                if (!l.view.addTarget(l.preNode.get(), 0, &kind, 1)) { YR_LOG("[screenmsaa] lane %u addTarget\n", v); return false; }
                Texture farDepth = l.prepass.depthTarget();
                if (samples > 1) {
                    RenderPassCreationOptions fo;
                    fo.width = W;
                    fo.height = H;
                    fo.sampleCount = samples;
                    fo.depth.format = TextureFormat::D32_FLOAT;
                    fo.depth.load = LoadOp::LOAD;
                    fo.depth.store = StoreOp::STORE;
                    fo.depth.sampledAfter = true;
                    fo.depth.resolve = DepthResolve::FARTHEST;
                    fo.depth.shareFrom = l.prepass;
                    l.farPass = Graphics::createRenderPass(fo);
                    if (!l.farPass) { YR_LOG("[screenmsaa] FARTHEST pass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                    l.farNode = makeUnique<PassGraph>(l.farPass, &l.farRecorder);
                    l.farNode->setPredecessor(0, l.preNode.get());
                    farDepth = l.farPass.depthTarget();
                }
                if (!l.pyramid.create(DepthPyramidReduce::NEAREST) || !l.pyramid.setSource(farDepth) || !l.ssr.create() || !l.ao.create() || !l.contact.create()) {
                    YR_LOG("[screenmsaa] lane %u nodes (result %u reason %u)\n", v, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                l.pyramid.setPredecessor(0, l.farNode ? l.farNode.get() : l.preNode.get());
                ScreenSpaceReflectionInput si;
                si.pyramid = &l.pyramid;
                si.surface = l.prepass.colorTarget(0);
                si.motion = l.prepass.colorTarget(1);
                si.history = historyTexture;
                AmbientOcclusionInput ai;
                ai.depth = l.prepass.depthTarget();
                ai.normal = l.prepass.colorTarget(0);
                ai.motion = l.prepass.colorTarget(1);
                ContactShadowInput ci;
                ci.depth = l.prepass.depthTarget();
                ci.normal = l.prepass.colorTarget(0);
                l.contact.setLength(0.5f);
                l.contact.setStepCount(16);
                l.contact.setThickness(0.2f);
                l.contact.setNormalOffset(0.01f);
                if (!l.ssr.setInput(si) || !l.ao.setInput(ai) || !l.contact.setInput(ci)) { YR_LOG("[screenmsaa] lane %u setInput (result %u)\n", v, unsigned(Graphics::lastResult())); return false; }
                metaOk = metaOk && l.ao.output().width() == W && l.ssr.output().width() == W && l.contact.output().width() == W && l.pyramid.levelCount() > 1;
                l.view.setAmbientOcclusion(&l.ao);
                l.view.setScreenSpaceReflection(&l.ssr);
                l.view.setContactShadow(&l.contact);
                l.ssr.setPredecessor(0, &l.pyramid);
                l.ssr.setPredecessor(1, fillNode.get());
                l.ao.setPredecessor(0, l.preNode.get());
                l.contact.setPredecessor(0, l.preNode.get());
                const Texture* srcs[OUTPUTS] = { &l.ao.output(), &l.ssr.output(), &l.contact.output() };
                ExecGraph* preds[OUTPUTS] = { &l.ao, &l.ssr, &l.contact };
                for (uint32_t k = 0; k < OUTPUTS; ++k) {
                    RenderPassCreationOptions so;
                    so.width = W;
                    so.height = H;
                    so.color[0].format = TextureFormat::RGBA16_FLOAT;
                    so.color[0].copySource = true;
                    l.showPasses[k] = Graphics::createRenderPass(so);
                    const ShaderModule& frag = k == 0 ? aoFrag : blitFrag;
                    l.shows[k] = l.showPasses[k] ? makePipeline(frag, l.showPasses[k]) : Pipeline();
                    l.sets[k] = l.shows[k] ? makeSet(frag, *srcs[k]) : ShaderResourceSet();
                    l.copies[k] = l.sets[k] ? Graphics::createColorCopyTarget(l.showPasses[k], 0, CopyTargetKind::BUFFER) : CopyTarget();
                    if (!l.copies[k]) { YR_LOG("[screenmsaa] lane %u show %u (result %u)\n", v, k, unsigned(Graphics::lastResult())); return false; }
                    l.recorders[k].pipeline = &l.shows[k];
                    l.recorders[k].set = &l.sets[k];
                    l.showNodes[k] = makeUnique<PassGraph>(l.showPasses[k], &l.recorders[k]);
                    l.showNodes[k]->setPredecessor(0, preds[k]);
                }
                if (v == 1) {
                    depthCopy = Graphics::createDepthCopyTarget(l.prepass, CopyTargetKind::BUFFER);
                    surfaceCopy = Graphics::createColorCopyTarget(l.prepass, 0, CopyTargetKind::BUFFER);
                    if (!depthCopy || !surfaceCopy) { YR_LOG("[screenmsaa] copy targets\n"); return false; }
                }
                return true;
            }

            static float half(const uint8_t* p) {
                uint16_t h; std::memcpy(&h, p, 2);
                const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                return s ? -v : v;
            }

            static void readRgba16(const ReadbackResult& r, uint32_t W, uint32_t H, Array<float>* o) {
                *o = Array<float>(size_t(W) * H * 4);
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) for (uint32_t c = 0; c < 4; ++c) {
                    (*o)[(size_t(y) * W + x) * 4 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 8 + c * 2);
                }
            }

            static void onOutput(const ReadbackResult& r, void* user) {
                const Reader* rd = static_cast<const Reader*>(user);
                ScreenMsaaBlock* self = rd->self;
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[screenmsaa] output (%u, %u) readback: result %u format %u\n", rd->lane, rd->output, unsigned(r.result), unsigned(r.format));
                    return;
                }
                readRgba16(r, self->W, self->H, &self->out[rd->lane][rd->output]);
            }

            static void onSurface(const ReadbackResult& r, void* user) {
                ScreenMsaaBlock* self = static_cast<ScreenMsaaBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[screenmsaa] surface readback: result %u format %u\n", unsigned(r.result), unsigned(r.format));
                    return;
                }
                readRgba16(r, self->W, self->H, &self->surface);
            }

            static void onDepth(const ReadbackResult& r, void* user) {
                ScreenMsaaBlock* self = static_cast<ScreenMsaaBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::D32_FLOAT) {
                    YR_LOG("[screenmsaa] depth readback: result %u format %u\n", unsigned(r.result), unsigned(r.format));
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                self->depth = Array<float>(size_t(self->W) * self->H);
                for (uint32_t y = 0; y < self->H; ++y) std::memcpy(&self->depth[size_t(y) * self->W], p + size_t(y) * r.rowBytes, size_t(self->W) * 4);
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
            uint32_t W = 0, H = 0, pending = 0;
            bool skipped = false, metaOk = true;
            Scene3D<> scene;
            Transform3D<> cam, lightT;
            Transform3D<> places[QUADS];
            SceneLight<> light;
            LitPipeline lit;
            LitMaterial materials[3];
            Mesh meshes[QUADS];
            RenderItem3D<> items[QUADS];
            ShaderModule vert, blitFrag, aoFrag, fillFrag;
            Sampler pointSampler;
            Pipeline fill, blockShow;
            ShaderResourceSet blockSet;
            UniquePtr<PassGraph> fillNode;
            FillRecorder fillRecorder;
            Texture historyTexture;
            Lane lanes[2];
            CopyTarget depthCopy, surfaceCopy;
            Reader readers[2 * OUTPUTS];
            Array<float> out[2][OUTPUTS], depth, surface;   // 읽은 행 순서
        };
    }

    GpuTestBlock* createScreenMsaaBlock() { return new ScreenMsaaBlock; }
}
