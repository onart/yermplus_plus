// ssaolit 블록(spec-09c RT4d-b): SSAO 를 읽는 쪽 — forward Lit 의 AO 판(LitScreenSpace::AMBIENT_OCCLUSION)·deferred ScreenSpaceComposite.
// 환경 YR_SSAOLIT 로 길을 고릅니다: forward(기본)·deferred·forward_probe·deferred_probe. 크기 256x144, 찍는 프레임 8.
//   장면  ssao 블록과 같은 바닥·벽·상자 둘(원근 카메라 (0, 1.6, 0), +Z, 세로 시야 60°), 머티리얼 기본색 0.8·양면, 반구 환경광 하늘 (0.6, 0.65, 0.7)·
//         땅 (0.25, 0.2, 0.15). 반구 길(forward·deferred)은 방향광 하나(세기 1.5, 아래·앞으로 나아감, 그림자 없음)가 있고 프로브 길은 빛이 없습니다
//         (프로브 GI 가 간접광 — 반구 환경광을 하늘로 봄).
//   노드  깊이·법선·모션 선행(LitPipeline::depthNormalMotionPrepass) → AmbientOcclusion(반지름 0.5·걸음 4) [→ 프로브 길은 ProbeGI(같은 선행 깊이·법선,
//         SceneAccelBuilder)]. 같은 프레임에 켬·끔 두 결과를 짓습니다:
//           forward   켬 = AO 판 LitPipeline 의 opaque(선행 깊이 shareFrom·LOAD), 끔 = AO 없는 LitPipeline 의 opaque(항목의 종류 머티리얼
//                     setPassMaterial 로 끔 판 머티리얼). 두 패스 모두 RGBA16F.
//           deferred  G 버퍼·조명 사슬(AO 판 LitPipeline 의 gbuffer, DeferredLighting) → 켬 = ScreenSpaceComposite(사슬 텍스처 + 가림), 끔 = 반구 길은
//                     누적을 옮긴 것, 프로브 길은 ProbeIndirectLighting(합성이 대신하는 패스).
//         블록 타깃은 켬 결과를 옮긴 것(TR 이 백엔드 사이를 비교)이고, 가림도 RGBA16F 패스에 옮겨(ssao_show.frag) 읽습니다.
//   기준  프레임 8 에 켬·끔·가림·선행 법선·깊이를 읽어 그린 픽셀(깊이 > 0)마다:
//           반구 길  켬 = 끔 − (1 − 가림) × 반구(법선) × 기본색  — 직접광에는 곱하지 않음(방향광이 있어 직접광을 곱하면 틀림). 기본색은 forward 가 0.8,
//                    deferred 는 G 버퍼 RGBA8 sRGB 로 반올림한 값.
//           프로브 길 켬 = 가림 × 끔(빛·방출이 없어 끔 = 프로브 간접광 뿐 — deferred 는 누적의 반구 환경광이 상쇄됨).
//         차 > 0.004 + 0.003 × |끔| 인 픽셀이 0.1 % 이하면 맞음(RGBA16F 반올림·G 버퍼 법선 12비트). 뜻: 가림 < 0.8 인 픽셀 중 끔 − 켬 > 0.01 이
//         100 px 이상(가림이 실제로 어둡게 함).
//   건너뜀 프로브 길은 RAY_QUERY·프로브가 없는 백엔드에서, deferred 는 WebGPU 에서(깊이를 보통 텍스처로 못 읽음 — yr_lit.h) 로그만 남기고 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_ambient_occlusion.h"
#include "../../src/scene/yr_probe_gi.h"
#include "subpass_full_vert_yrsh.h"
#include "ssao_show_frag_yrsh.h"
#include "ssaolit_blit_frag_yrsh.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        constexpr float PI = 3.14159265358979f;
        constexpr float FOV = 60.0f * PI / 180.0f, NEAR_Z = 0.1f, FAR_Z = 100.0f, EYE_Y = 1.6f;
        constexpr float BASE = 0.8f;
        constexpr float SKY[3] = { 0.6f, 0.65f, 0.7f }, GROUND[3] = { 0.25f, 0.2f, 0.15f };
        constexpr uint32_t QUADS = 10, FRAME = 8;

        struct V3 {
            float x = 0, y = 0, z = 0;
            V3() = default;
            V3(float a, float b, float c) : x(a), y(b), z(c) {}
        };

        float srgbRound(float linear) {
            const float s = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
            const float q = std::nearbyint(s * 255.0f) / 255.0f;
            return q <= 0.04045f ? q / 12.92f : std::pow((q + 0.055f) / 1.055f, 2.4f);
        }

        class SsaoLitBlock final : public GpuTestBlock, public PassRecorder {
        public:
            SsaoLitBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(FOV, NEAR_Z, FAR_Z);
                cam.setLocalPosition(vec3(0.0f, EYE_Y, 0.0f));
            }
            ~SsaoLitBlock() override {
                view.setAmbientOcclusion(nullptr);
                view.setProbeGI(nullptr);
                probe.setAccel(nullptr);
                if (prepassNode) { view.removeTarget(prepassNode.get()); }
                if (!deferred && onNode) { view.removeTarget(onNode.get()); }
                if (!deferred && offNode) { view.removeTarget(offNode.get()); }
                if (gbufferNode) { view.removeTarget(gbufferNode.get()); }
                composite.clearTarget();
                indirect.clearTarget();
                deferredLight.clearTarget();
                if (offNode && offNode->getRecorder() == &accumRecorder) { offNode->setRecorder(nullptr); }
                if (showNode) { showNode->setRecorder(nullptr); }
                if (node) { node->setRecorder(nullptr); }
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
                if (W != 256 || H != 144) { YR_LOG("[ssaolit] size must be 256x144\n"); return false; }
                const char* mode = std::getenv("YR_SSAOLIT");
                const char* m = mode ? mode : "forward";
                deferred = std::strcmp(m, "deferred") == 0 || std::strcmp(m, "deferred_probe") == 0;
                probes = std::strcmp(m, "forward_probe") == 0 || std::strcmp(m, "deferred_probe") == 0;
                if (!deferred && !probes && std::strcmp(m, "forward") != 0) { YR_LOG("[ssaolit] unknown YR_SSAOLIT=%s\n", m); return false; }
                YR_LOG("[ssaolit] mode %s\n", m);
                if (!Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)) { YR_LOG("[ssaolit] RG16_FLOAT is not a color target here\n"); return false; }
                if (deferred && std::strcmp(backendName(), "webgpu") == 0) {
                    YR_LOG("[ssaolit] deferred skipped on webgpu (depth as a plain texture)\n");
                    GpuTest::notImplemented("webgpu_depth_texture");   // 깊이를 보통 텍스처로 읽는 길이 WebGPU 에 아직 없음(yr_lit.h)
                    skipped = true;
                    return true;
                }
                const LitIndirectMode indirectMode = probes ? LitIndirectMode::PROBES : LitIndirectMode::AMBIENT;
                if (probes) {
                    if (!probe.create(ProbeGIOptions())) {
                        YR_LOG("[ssaolit] ProbeGI::create failed (result %u reason %u) — skipped\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        // 기능이 있는데 만들기가 실패하면 실패(그림 없이 통과하지 않게)
                        if (Graphics::supports(GfxFeature::COMPUTE) && Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D)) { return false; }
                        if (!Graphics::supports(GfxFeature::COMPUTE)) { GpuTest::skipped("COMPUTE"); }
                        if (!Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D)) { GpuTest::skipped("STORAGE_TEXTURE_3D"); }
                        skipped = true;
                        return true;
                    }
                    if (!Graphics::supports(GfxFeature::RAY_QUERY)) { YR_LOG("[ssaolit] no RAY_QUERY — skipped\n"); GpuTest::skipped("RAY_QUERY"); skipped = true; return true; }
                }
                if (!litOn.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, indirectMode, LitExtraKind::NORMAL_MOTION_PREPASS,
                                  LitScreenSpace::AMBIENT_OCCLUSION)
                    || !litOff.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, indirectMode)) {
                    YR_LOG("[ssaolit] LitPipeline::create (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                const bool screenOk = litOn.getScreenSpace().has(LitScreenSpace::AMBIENT_OCCLUSION) && !litOff.getScreenSpace().any();
                for (LitMaterial* mat : { &matOn, &matOff }) {
                    if (!mat->create(mat == &matOn ? litOn : litOff, LitMode::SOLID) || !mat->setDoubleSided(true) || !mat->setBaseColor(vec4(BASE, BASE, BASE, 1))) {
                        YR_LOG("[ssaolit] material\n");
                        return false;
                    }
                }
                flagOk = screenOk && matOn.usesScreenSpaceViewSet(litOn.opaque()) == BitFlags<LitScreenSpace>(LitScreenSpace::AMBIENT_OCCLUSION) && !matOn.usesScreenSpaceViewSet(litOn.depthNormalMotionPrepass()).any()
                    && !matOn.usesScreenSpaceViewSet(litOn.gbuffer()).any() && !matOff.usesScreenSpaceViewSet(litOff.opaque()).any()
                    && matOn.usesProbeViewSet(litOn.opaque()) == probes;
                // 바닥·벽·상자 둘(ssao 블록과 같음)
                const float b1[6] = { -1.5f, 0.0f, 3.0f, 0.5f, 0.6f, 4.0f }, b2[6] = { 1.5f, 0.0f, 5.0f, 3.0f, 1.2f, 6.0f };
                uint32_t q = 0;
                bool ok = addQuad(q++, V3(-20, 0, 0.2f), V3(-20, 0, 30), V3(20, 0, 30), V3(20, 0, 0.2f), V3(0, 1, 0))
                    && addQuad(q++, V3(-20, 0, 6), V3(-20, 20, 6), V3(20, 20, 6), V3(20, 0, 6), V3(0, 0, -1));
                for (const float* b : { b1, b2 }) {
                    ok = ok && addQuad(q++, V3(b[0], b[4], b[2]), V3(b[0], b[4], b[5]), V3(b[3], b[4], b[5]), V3(b[3], b[4], b[2]), V3(0, 1, 0))
                        && addQuad(q++, V3(b[0], b[1], b[2]), V3(b[0], b[4], b[2]), V3(b[3], b[4], b[2]), V3(b[3], b[1], b[2]), V3(0, 0, -1))
                        && addQuad(q++, V3(b[0], b[1], b[2]), V3(b[0], b[1], b[5]), V3(b[0], b[4], b[5]), V3(b[0], b[4], b[2]), V3(-1, 0, 0))
                        && addQuad(q++, V3(b[3], b[1], b[2]), V3(b[3], b[4], b[2]), V3(b[3], b[4], b[5]), V3(b[3], b[1], b[5]), V3(1, 0, 0));
                }
                if (!ok || q != QUADS) { YR_LOG("[ssaolit] meshes\n"); return false; }
                scene.setAmbient(vec3(SKY[0], SKY[1], SKY[2]), vec3(GROUND[0], GROUND[1], GROUND[2]));
                if (!probes) {
                    lightT.setLocalRotation(quat::rotation(vec3(1, 0, 0), PI / 3.0f));   // +Z(나아가는 쪽) → 아래·앞
                    light.setType(LightType::DIRECTIONAL);
                    light.setIntensity(1.5f);
                    light.setColor(vec3(1, 1, 1));
                    light.source.attachTo(&lightT);
                    scene.addLight(&light);
                }
                // 선행
                RenderPassCreationOptions po;
                po.width = W;
                po.height = H;
                po.color[0].format = TextureFormat::RG16_FLOAT;
                po.color[0].sampledAfter = true;
                po.color[0].copySource = true;
                po.color[1].format = TextureFormat::RG16_FLOAT;
                po.color[1].sampledAfter = true;
                po.depth.format = TextureFormat::D32_FLOAT;
                po.depth.store = StoreOp::STORE;
                po.depth.sampledAfter = true;
                po.depth.copySource = true;
                RenderPass prepass = Graphics::createRenderPass(po);
                if (!prepass) { YR_LOG("[ssaolit] prepass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                prepassNode = makeUnique<PassGraph>(prepass);
                const ScenePass preKind = litOn.depthNormalMotionPrepass();
                if (!view.addTarget(prepassNode.get(), 0, &preKind, 1)) { YR_LOG("[ssaolit] addTarget prepass\n"); return false; }
                normalCopy = Graphics::createColorCopyTarget(prepass, 0, CopyTargetKind::BUFFER);
                depthCopy = Graphics::createDepthCopyTarget(prepass, CopyTargetKind::BUFFER);
                // SSAO
                if (!ao.create()) { YR_LOG("[ssaolit] AmbientOcclusion::create (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                AmbientOcclusionInput in;
                in.depth = prepass.depthTarget();
                in.normal = prepass.colorTarget(0);
                in.motion = prepass.colorTarget(1);
                if (!ao.setInput(in)) { YR_LOG("[ssaolit] AmbientOcclusion::setInput\n"); return false; }
                view.setAmbientOcclusion(&ao);
                ao.setPredecessor(0, prepassNode.get());
                // 프로브
                if (probes) {
                    accel.setGeometryAccess(SceneGeometryAccess::POOL);   // ProbeGI 의 추적이 기하 풀을 읽음
                    if (!accel.setScene(&scene)) { YR_LOG("[ssaolit] SceneAccelBuilder::setScene\n"); return false; }
                    view.setProbeGI(&probe);
                    ProbeGIInput pin;
                    pin.depth = prepass.depthTarget();
                    pin.normal = prepass.colorTarget(0);
                    pin.encoding = ProbeNormalEncoding::OCTAHEDRAL;
                    if (!probe.setInput(pin) || !probe.setAccel(&accel)) { YR_LOG("[ssaolit] ProbeGI setInput / setAccel\n"); return false; }
                    probe.setPredecessor(0, prepassNode.get());
                    probe.setPredecessor(1, &accel);
                }
                // 옮기는 셰이더·샘플러
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                ShaderModuleCreationOptions fo{ ssaolit_blit_frag_yrsh, ssaolit_blit_frag_yrsh_size };
                blitFrag = vert ? Graphics::createShaderModule(fo) : ShaderModule();
                ShaderModuleCreationOptions so{ ssao_show_frag_yrsh, ssao_show_frag_yrsh_size };
                showFrag = blitFrag ? Graphics::createShaderModule(so) : ShaderModule();
                SamplerCreationOptions sa;
                sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
                pointSampler = showFrag ? Graphics::createSampler(sa) : Sampler();
                if (!pointSampler) { YR_LOG("[ssaolit] blit shaders\n"); return false; }
                RenderPassCreationOptions ro;
                ro.width = W;
                ro.height = H;
                ro.color[0].format = TextureFormat::RGBA16_FLOAT;
                ro.color[0].sampledAfter = true;
                ro.color[0].copySource = true;
                if (!(deferred ? buildDeferred(ro) : buildForward(ro, prepass))) { return false; }
                // 가림을 옮기는 패스
                RenderPass showPass = Graphics::createRenderPass(ro);
                if (!showPass) { YR_LOG("[ssaolit] show pass\n"); return false; }
                showNode = makeUnique<PassGraph>(showPass);
                showRecorder.owner = this;
                showRecorder.which = 1;
                showNode->setRecorder(&showRecorder);
                showNode->setPredecessor(0, &ao);
                showPipeline = makePipeline(showFrag, showPass);
                showSet = makeSet(showFrag, ao.output());
                onCopy = Graphics::createColorCopyTarget(onNode->getPass(), 0, CopyTargetKind::BUFFER);
                offCopy = Graphics::createColorCopyTarget(offNode->getPass(), 0, CopyTargetKind::BUFFER);
                aoCopy = Graphics::createColorCopyTarget(showPass, 0, CopyTargetKind::BUFFER);
                if (!showPipeline || !showSet || !normalCopy || !depthCopy || !onCopy || !offCopy || !aoCopy) {
                    YR_LOG("[ssaolit] show / copy targets (result %u)\n", unsigned(Graphics::lastResult()));
                    return false;
                }
                // 블록 타깃: 켬 결과
                targetPipeline = makePipeline(blitFrag, target.getPass());
                targetSet = makeSet(blitFrag, onNode->getPass().colorTarget(0));
                if (!targetPipeline || !targetSet) { YR_LOG("[ssaolit] target blit\n"); return false; }
                target.setPredecessor(0, onNode.get());
                target.setPredecessor(1, offNode.get());
                target.setPredecessor(2, showNode.get());
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                if (frame == FRAME) {
                    prepassNode->copyColorAfter(0, normalCopy);
                    prepassNode->copyDepthAfter(depthCopy);
                    onNode->copyColorAfter(0, onCopy);
                    offNode->copyColorAfter(0, offCopy);
                    showNode->copyColorAfter(0, aoCopy);
                    pending = 5;
                }
                else if (frame == FRAME + 1) {
                    Graphics::readback(normalCopy, onNormal, this);
                    Graphics::readback(depthCopy, onDepth, this);
                    Graphics::readback(onCopy, onOn, this);
                    Graphics::readback(offCopy, onOff, this);
                    Graphics::readback(aoCopy, onAo, this);
                }
            }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                DrawItem d;
                d.pipeline = &targetPipeline;
                d.sets[0] = &targetSet;
                d.count = 3;
                pass.record(d);
            }

            bool busy() const override { return pending > 0; }

            bool passed() const override {
                if (skipped) { return true; }
                if (depth.empty() || normal.empty() || on.empty() || off.empty() || occ.empty()) { YR_LOG("[ssaolit] readback missing\n"); return false; }
                const float base = deferred ? srgbRound(BASE) : BASE;
                uint32_t drawn = 0, bad = 0, effect = 0;
                float worst = 0.0f, aoMin = 1.0f;
                for (uint32_t i = 0; i < W * H; ++i) {
                    if (!(depth[i] > 0.0f)) { continue; }
                    ++drawn;
                    const float a = occ[i];
                    aoMin = a < aoMin ? a : aoMin;
                    float nx = normal[i * 2], ny = normal[i * 2 + 1], nz = 1.0f - std::fabs(nx) - std::fabs(ny);
                    if (nz < 0.0f) {
                        const float ox = nx, oy = ny;
                        nx = (1.0f - std::fabs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
                        ny = (1.0f - std::fabs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
                    }
                    const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                    const float t = (ny / len) * 0.5f + 0.5f;
                    bool pixelBad = false;
                    for (int c = 0; c < 3; ++c) {
                        const float o = off[i * 4 + c], g = on[i * 4 + c];
                        const float hemi = GROUND[c] + (SKY[c] - GROUND[c]) * t;
                        const float want = probes ? a * o : o - (1.0f - a) * hemi * base;
                        const float e = std::fabs(g - want);
                        worst = e > worst ? e : worst;
                        if (e > 0.004f + 0.003f * std::fabs(o)) { pixelBad = true; }
                    }
                    if (pixelBad) { ++bad; }
                    if (a < 0.8f && off[i * 4 + 1] - on[i * 4 + 1] > 0.01f) { ++effect; }
                }
                const bool ok = drawn > W * H / 2 && bad <= W * H / 1000 && effect >= 100 && flagOk;
                YR_LOG("[ssaolit] %s%s: drawn %u, over tolerance %u (max %.5f), occluded and darker %u, min occlusion %.3f, flags %s — %s\n",
                       deferred ? "deferred" : "forward", probes ? " probes" : "", drawn, bad, worst, effect, aoMin, flagOk ? "ok" : "WRONG", ok ? "ok" : "FAIL");
                return ok;
            }

        private:
            /// 안 패스(가림 옮기기 0 · 끔 판 반구 누적 옮기기 2)의 기록 콜백.
            struct Recorder final : PassRecorder {
                SsaoLitBlock* owner = nullptr;
                uint32_t which = 0;
                void record(RenderPass& pass) override {
                    DrawItem d;
                    d.pipeline = which == 1 ? &owner->showPipeline : &owner->accumPipeline;
                    d.sets[0] = which == 1 ? &owner->showSet : &owner->accumSet;
                    d.count = 3;
                    pass.record(d);
                }
            };

            Pipeline makePipeline(const ShaderModule& frag, const RenderPass& pass) const {
                PipelineCreationOptions sp;
                sp.vertexShader = &vert;
                sp.fragmentShader = &frag;
                sp.cullMode = Culling::NONE;
                sp.depthStencil.depthTest = false;
                sp.depthStencil.depthWrite = false;
                sp.targets = pass.targetLayout();
                return Graphics::createPipeline(sp);
            }

            ShaderResourceSet makeSet(const ShaderModule& frag, const Texture& t) const {
                const Texture* ts[1] = { &t };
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

            bool buildForward(const RenderPassCreationOptions& ro, const RenderPass& prepass) {
                // 켬은 선행 깊이를 빌리고(shareFrom·LOAD, 불투명 EQUAL), 끔은 자기 깊이(CLEAR)에 끔 판의 깊이 선행 + 불투명을 그립니다 — 한 깊이를 두 패스가
                // 빌릴 때 앞 패스의 깊이 store 가 기본 DISCARD 면 D3D12 는 실제로 버려 뒤 패스가 그리지 못함(Vulkan 은 우연히 남음 — 2026-11-18 확인).
                RenderPassCreationOptions mo = ro;
                mo.depth.format = TextureFormat::D32_FLOAT;
                mo.depth.load = LoadOp::LOAD;
                mo.depth.shareFrom = prepass;
                RenderPass onPass = Graphics::createRenderPass(mo);
                RenderPassCreationOptions fo = ro;
                fo.depth.format = TextureFormat::D32_FLOAT;
                RenderPass offPass = onPass ? Graphics::createRenderPass(fo) : RenderPass();
                if (!offPass) { YR_LOG("[ssaolit] forward passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                onNode = makeUnique<PassGraph>(onPass);
                offNode = makeUnique<PassGraph>(offPass);
                const ScenePass onKind = litOn.opaque(), offKinds[2] = { litOff.depthPrepass(), litOff.opaque() };
                for (uint32_t i = 0; i < QUADS; ++i) {
                    if (!items[i].setPassMaterial(offKinds[0], &matOff) || !items[i].setPassMaterial(offKinds[1], &matOff)) { YR_LOG("[ssaolit] setPassMaterial\n"); return false; }
                }
                if (!view.addTarget(onNode.get(), 0, &onKind, 1) || !view.addTarget(offNode.get(), 0, offKinds, 2)) { YR_LOG("[ssaolit] addTarget main\n"); return false; }
                onNode->setPredecessor(1, &ao);
                if (probes) {
                    onNode->setPredecessor(2, &probe);
                    offNode->setPredecessor(2, &probe);
                }
                return true;
            }

            bool buildDeferred(const RenderPassCreationOptions& ro) {
                RenderPassChainCreationOptions co;
                co.width = W;
                co.height = H;
                co.color[0].format = TextureFormat::RGBA16_FLOAT;
                co.color[0].sampledAfter = true;
                co.color[1].format = TextureFormat::RGBA8_SRGB;
                co.color[1].sampledAfter = true;
                co.color[2].format = TextureFormat::RGBA8_UNORM;
                co.color[2].sampledAfter = true;
                co.color[3].format = TextureFormat::RGBA8_UNORM;
                co.color[3].store = StoreOp::DISCARD;
                co.depth.format = TextureFormat::D32_FLOAT;
                co.depth.sampledAfter = true;
                co.subpassCount = 2;
                co.subpasses[0].colorMask = 0xFu;
                co.subpasses[0].depth = SubpassDepth::READ_WRITE;
                co.subpasses[1].colorMask = 0x1u;
                co.subpasses[1].inputMask = 0xEu;
                co.subpasses[1].depth = SubpassDepth::INPUT;
                chain = Graphics::createRenderPassChain(co);
                if (!chain) { YR_LOG("[ssaolit] chain (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                gbufferNode = makeUnique<SubpassGraph>(chain, 0);
                lightingNode = makeUnique<SubpassGraph>(chain, 1);
                const ScenePass gk = litOn.gbuffer();
                if (!view.addTarget(gbufferNode.get(), 0, &gk, 1) || !deferredLight.create(litOn)) { YR_LOG("[ssaolit] G buffer\n"); return false; }
                deferredLight.setView(&view, 0);
                if (!deferredLight.setTarget(lightingNode.get(), 0)) { return false; }
                lightingNode->setPredecessor(1, gbufferNode.get());
                RenderPass onPass = Graphics::createRenderPass(ro);
                RenderPass offPass = onPass ? Graphics::createRenderPass(ro) : RenderPass();
                if (!offPass) { YR_LOG("[ssaolit] deferred passes\n"); return false; }
                onNode = makeUnique<PassGraph>(onPass);
                offNode = makeUnique<PassGraph>(offPass);
                // 켬: 합성
                const bool createOk = composite.create(litOn);
                if (!createOk || composite.isProbes() != probes
                    || !composite.setSources(chain.colorTarget(0), chain.colorTarget(1), chain.colorTarget(2), chain.depthTarget(), ao.output())) {
                    YR_LOG("[ssaolit] ScreenSpaceComposite (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                composite.setView(&view, 0);
                if (!composite.setTarget(onNode.get(), 0)) { return false; }
                onNode->setPredecessor(1, &ao);
                onNode->setPredecessor(2, lightingNode.get());
                // 끔
                if (probes) {
                    if (!indirect.create(litOn) || !indirect.setSources(chain.colorTarget(0), chain.colorTarget(1), chain.colorTarget(2), chain.depthTarget())) {
                        YR_LOG("[ssaolit] ProbeIndirectLighting\n");
                        return false;
                    }
                    indirect.setView(&view, 0);
                    if (!indirect.setTarget(offNode.get(), 0)) { return false; }
                    onNode->setPredecessor(3, &probe);
                    offNode->setPredecessor(1, &probe);
                }
                else {
                    accumPipeline = makePipeline(blitFrag, offPass);
                    accumSet = makeSet(blitFrag, chain.colorTarget(0));
                    if (!accumPipeline || !accumSet) { YR_LOG("[ssaolit] accumulation blit\n"); return false; }
                    accumRecorder.owner = this;
                    accumRecorder.which = 2;
                    offNode->setRecorder(&accumRecorder);
                }
                offNode->setPredecessor(2, lightingNode.get());
                return true;
            }

            static float half(const uint8_t* p) {
                uint16_t h; std::memcpy(&h, p, 2);
                const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                return s ? -v : v;
            }

            bool addQuad(uint32_t i, const V3& a, const V3& b, const V3& c, const V3& d, const V3& n) {
                struct Vtx { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                const V3 ps[4] = { a, b, c, d };
                Vtx vtx[4];
                float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };
                for (int k = 0; k < 4; ++k) {
                    vtx[k] = { ps[k].x, ps[k].y, ps[k].z, n.x, n.y, n.z, 0, 0, 0, 0, 0, 0 };
                    const float c3[3] = { ps[k].x, ps[k].y, ps[k].z };
                    for (int j = 0; j < 3; ++j) {
                        lo[j] = c3[j] < lo[j] ? c3[j] : lo[j];
                        hi[j] = c3[j] > hi[j] ? c3[j] : hi[j];
                    }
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
                it.setMaterial(&matOn);
                it.setRepresentativeColor(vec3(BASE, BASE, BASE), vec3(0, 0, 0));
                SceneGeometry g; g.mesh = meshes[i]; g.count = 6;
                it.setGeometry(g);
                it.source.attachTo(&places[i]);
                scene.add(&it);
                return true;
            }

            /// RGBA16F 읽기 → out(RGBA float, 읽은 행 순서).
            static bool readRgba16(const ReadbackResult& r, uint32_t W, uint32_t H, Array<float>* out, const char* what) {
                if (r.result != GfxResult::OK || !r.data || r.width != W || r.height != H || r.format != TextureFormat::RGBA16_FLOAT) {
                    YR_LOG("[ssaolit] %s readback: result %u format %u\n", what, unsigned(r.result), unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                *out = Array<float>(size_t(W) * H * 4);
                for (uint32_t y = 0; y < H; ++y) for (uint32_t x = 0; x < W; ++x) for (int c = 0; c < 4; ++c) {
                    (*out)[(size_t(y) * W + x) * 4 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 8 + c * 2);
                }
                return true;
            }

            static void onOn(const ReadbackResult& r, void* user) {
                SsaoLitBlock* self = static_cast<SsaoLitBlock*>(user);
                --self->pending;
                readRgba16(r, self->W, self->H, &self->on, "on");
            }

            static void onOff(const ReadbackResult& r, void* user) {
                SsaoLitBlock* self = static_cast<SsaoLitBlock*>(user);
                --self->pending;
                readRgba16(r, self->W, self->H, &self->off, "off");
            }

            static void onAo(const ReadbackResult& r, void* user) {
                SsaoLitBlock* self = static_cast<SsaoLitBlock*>(user);
                --self->pending;
                Array<float> rgba;
                if (!readRgba16(r, self->W, self->H, &rgba, "occlusion")) { return; }
                self->occ = Array<float>(size_t(self->W) * self->H);
                for (size_t i = 0; i < self->occ.size(); ++i) { self->occ[i] = rgba[i * 4]; }
            }

            static void onNormal(const ReadbackResult& r, void* user) {
                SsaoLitBlock* self = static_cast<SsaoLitBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::RG16_FLOAT) {
                    YR_LOG("[ssaolit] normal readback: result %u format %u\n", unsigned(r.result), unsigned(r.format));
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                self->normal = Array<float>(size_t(self->W) * self->H * 2);
                for (uint32_t y = 0; y < self->H; ++y) for (uint32_t x = 0; x < self->W; ++x) for (int c = 0; c < 2; ++c) {
                    self->normal[(size_t(y) * self->W + x) * 2 + c] = half(p + size_t(y) * r.rowBytes + size_t(x) * 4 + c * 2);
                }
            }

            static void onDepth(const ReadbackResult& r, void* user) {
                SsaoLitBlock* self = static_cast<SsaoLitBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::D32_FLOAT) {
                    YR_LOG("[ssaolit] depth readback: result %u format %u\n", unsigned(r.result), unsigned(r.format));
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                self->depth = Array<float>(size_t(self->W) * self->H);
                for (uint32_t y = 0; y < self->H; ++y) std::memcpy(&self->depth[size_t(y) * self->W], p + size_t(y) * r.rowBytes, size_t(self->W) * 4);
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0, pending = 0;
            bool deferred = false, probes = false, skipped = false, flagOk = false;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam, lightT;
            Transform3D<> places[QUADS];
            SceneLight<> light;
            LitPipeline litOn, litOff;
            LitMaterial matOn, matOff;
            Mesh meshes[QUADS];
            RenderItem3D<> items[QUADS];
            UniquePtr<PassGraph> prepassNode, onNode, offNode, showNode;
            CopyTarget normalCopy, depthCopy, onCopy, offCopy, aoCopy;
            AmbientOcclusion ao;
            ProbeGI probe;
            SceneAccelBuilder accel;
            RenderPassChain chain;
            UniquePtr<SubpassGraph> gbufferNode, lightingNode;
            DeferredLighting deferredLight;
            ProbeIndirectLighting indirect;
            ScreenSpaceComposite composite;
            ShaderModule vert, blitFrag, showFrag;
            Sampler pointSampler;
            Pipeline targetPipeline, showPipeline, accumPipeline;
            ShaderResourceSet targetSet, showSet, accumSet;
            Recorder showRecorder, accumRecorder;
            Array<float> depth, normal, on, off, occ;   // 읽은 행 순서
        };
    }

    GpuTestBlock* createSsaoLitBlock() { return new SsaoLitBlock; }
}
