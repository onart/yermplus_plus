// ssrlit 블록(spec-09c RT4e-b): SSR 을 읽는 쪽 — forward Lit 의 SSR 판(LitScreenSpace::REFLECTION, AO 와 함께면 AO+SSR 판)·deferred
// ScreenSpaceComposite 의 SSR 판. 환경 YR_SSRLIT 로 길을 고릅니다: forward(기본)·deferred·forward_probe·deferred_probe·forward_ao·deferred_ao.
// 크기 256x144, 찍는 프레임 8.
//   장면  ssaolit 블록과 같은 바닥·벽·상자 둘·반구 환경광(하늘 (0.6, 0.65, 0.7)·땅 (0.25, 0.2, 0.15)). 머티리얼은 기본색 0.8·금속도 1·거칠기 0.2·
//         양면(F = F0 = 기본색 — 거칠기 넣은 Schlick 의 max(1 − 거칠기, F0) = F0). 반구 길은 방향광 하나(ssaolit 과 같음), 프로브 길은 빛 없음.
//   노드  깊이·표면·모션 선행(LitPipeline::depthSurfaceMotionPrepass) → DepthPyramid(NEAREST) → ScreenSpaceReflection(기본 손잡이, history = 이번
//         프레임의 끔 결과 — 멈춘 장면이라 지난 프레임과 같음) [→ _ao 길은 AmbientOcclusion(같은 선행), 프로브 길은 ProbeGI]. 같은 프레임에 켬·끔:
//           forward   켬 = 화면 공간 판 LitPipeline 의 opaque(선행 깊이 shareFrom·LOAD), 끔 = 화면 공간 없는 LitPipeline 의 깊이 선행 + opaque
//                     (자기 깊이, setPassMaterial).
//           deferred  G 버퍼·조명 사슬(첨부 3 sampledAfter·STORE — 금속도) → 켬 = ScreenSpaceComposite(사슬 + [가림] + 첨부 3 + 반사), 끔 = 반구 길은
//                     누적을 옮긴 것, 프로브 길은 ProbeIndirectLighting.
//         블록 타깃은 켬 결과를 옮긴 것이고, 반사(ssaolit_blit.frag)·가림(ssao_show.frag)도 RGBA16F 패스에 옮겨 읽습니다.
//   기준  프레임 8 에 켬·끔·반사·[가림]·선행 표면·깊이를 읽어 그린 픽셀(깊이 > 0)마다 n = 표면 법선, v = 카메라 쪽, r = reflect(−v, n),
//         F = F0 + (max(1 − 거칠기, F0) − F0)(1 − n·v)⁵(F0 = 기본색 — deferred 는 RGBA8 sRGB 반올림), 대체 = 반구(r):
//           반구 길    켬 = 끔 − [(1 − 가림) × 반구(n) × 기본색] + F × (반사 rgb + (1 − a) × 대체 × [가림])
//           프로브 길  a ≥ 0.999 인 픽셀은 켬 = 끔 + F × 반사 rgb(대체 항이 0 — 프로브 대체는 CPU 가 모름), 그 밖은 켬 ≥ 끔.
//         차 > 0.006 + 0.004 × max(|끔|, |기준|) 인 픽셀이 0.1 % 이하면 맞음. 뜻: a > 0.5 이고 켬 − 끔 > 0.05(G) 인 픽셀이 500 이상.
//   건너뜀 프로브 길은 RAY_QUERY·프로브가 없는 백엔드에서, deferred 는 WebGPU 에서 notImplemented(ssaolit 과 같음).
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_ambient_occlusion.h"
#include "../../src/scene/yr_depth_pyramid.h"
#include "../../src/scene/yr_screen_reflection.h"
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
        constexpr float BASE = 0.8f, METALLIC = 1.0f, ROUGHNESS = 0.2f;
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

        class SsrLitBlock final : public GpuTestBlock, public PassRecorder {
        public:
            SsrLitBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(FOV, NEAR_Z, FAR_Z);
                cam.setLocalPosition(vec3(0.0f, EYE_Y, 0.0f));
            }
            ~SsrLitBlock() override {
                view.setScreenSpaceReflection(nullptr);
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
                if (ssrShowNode) { ssrShowNode->setRecorder(nullptr); }
                if (aoShowNode) { aoShowNode->setRecorder(nullptr); }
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
                if (W != 256 || H != 144) { YR_LOG("[ssrlit] size must be 256x144\n"); return false; }
                const char* mode = std::getenv("YR_SSRLIT");
                const char* m = mode ? mode : "forward";
                deferred = std::strncmp(m, "deferred", 8) == 0;
                probes = std::strcmp(m, "forward_probe") == 0 || std::strcmp(m, "deferred_probe") == 0;
                withAo = std::strcmp(m, "forward_ao") == 0 || std::strcmp(m, "deferred_ao") == 0;
                if (!probes && !withAo && std::strcmp(m, "forward") != 0 && std::strcmp(m, "deferred") != 0) { YR_LOG("[ssrlit] unknown YR_SSRLIT=%s\n", m); return false; }
                YR_LOG("[ssrlit] mode %s\n", m);
                if (!Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)) { YR_LOG("[ssrlit] RG16_FLOAT is not a color target here\n"); return false; }
                if (deferred && std::strcmp(backendName(), "webgpu") == 0) {
                    YR_LOG("[ssrlit] deferred skipped on webgpu (depth as a plain texture)\n");
                    GpuTest::notImplemented("webgpu_depth_texture");
                    skipped = true;
                    return true;
                }
                const LitIndirectMode indirectMode = probes ? LitIndirectMode::PROBES : LitIndirectMode::AMBIENT;
                if (probes) {
                    if (!probe.create(ProbeGIOptions())) {
                        YR_LOG("[ssrlit] ProbeGI::create failed (result %u reason %u) — skipped\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        if (Graphics::supports(GfxFeature::COMPUTE) && Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D)) { return false; }
                        if (!Graphics::supports(GfxFeature::COMPUTE)) { GpuTest::skipped("COMPUTE"); }
                        if (!Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D)) { GpuTest::skipped("STORAGE_TEXTURE_3D"); }
                        skipped = true;
                        return true;
                    }
                    if (!Graphics::supports(GfxFeature::RAY_QUERY)) { YR_LOG("[ssrlit] no RAY_QUERY — skipped\n"); GpuTest::skipped("RAY_QUERY"); skipped = true; return true; }
                }
                const BitFlags<LitScreenSpace> effects = withAo ? LitScreenSpace::AMBIENT_OCCLUSION | LitScreenSpace::REFLECTION : BitFlags<LitScreenSpace>(LitScreenSpace::REFLECTION);
                if (!litOn.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, indirectMode, LitExtraKind::SURFACE_MOTION_PREPASS, effects)
                    || !litOff.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, indirectMode)) {
                    YR_LOG("[ssrlit] LitPipeline::create (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                for (LitMaterial* mat : { &matOn, &matOff }) {
                    if (!mat->create(mat == &matOn ? litOn : litOff, LitMode::SOLID) || !mat->setDoubleSided(true) || !mat->setBaseColor(vec4(BASE, BASE, BASE, 1))
                        || !mat->setMetallic(METALLIC) || !mat->setRoughness(ROUGHNESS)) {
                        YR_LOG("[ssrlit] material\n");
                        return false;
                    }
                }
                flagOk = litOn.getScreenSpace() == effects && matOn.usesScreenSpaceViewSet(litOn.opaque()) == effects
                    && !matOn.usesScreenSpaceViewSet(litOn.depthSurfaceMotionPrepass()).any()
                    && !matOn.usesScreenSpaceViewSet(litOn.gbuffer()).any() && !matOff.usesScreenSpaceViewSet(litOff.opaque()).any()
                    && matOn.usesProbeViewSet(litOn.opaque()) == probes;
                // 바닥·벽·상자 둘(ssaolit 블록과 같음)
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
                if (!ok || q != QUADS) { YR_LOG("[ssrlit] meshes\n"); return false; }
                scene.setAmbient(vec3(SKY[0], SKY[1], SKY[2]), vec3(GROUND[0], GROUND[1], GROUND[2]));
                if (!probes) {
                    lightT.setLocalRotation(quat::rotation(vec3(1, 0, 0), PI / 3.0f));
                    light.setType(LightType::DIRECTIONAL);
                    light.setIntensity(1.5f);
                    light.setColor(vec3(1, 1, 1));
                    light.source.attachTo(&lightT);
                    scene.addLight(&light);
                }
                // 선행(표면·모션)
                RenderPassCreationOptions po;
                po.width = W;
                po.height = H;
                po.color[0].format = TextureFormat::RGBA16_FLOAT;
                po.color[0].sampledAfter = true;
                po.color[0].copySource = true;
                po.color[1].format = TextureFormat::RG16_FLOAT;
                po.color[1].sampledAfter = true;
                po.depth.format = TextureFormat::D32_FLOAT;
                po.depth.store = StoreOp::STORE;
                po.depth.sampledAfter = true;
                po.depth.copySource = true;
                RenderPass prepass = Graphics::createRenderPass(po);
                if (!prepass) { YR_LOG("[ssrlit] prepass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                prepassNode = makeUnique<PassGraph>(prepass);
                const ScenePass preKind = litOn.depthSurfaceMotionPrepass();
                if (!view.addTarget(prepassNode.get(), 0, &preKind, 1)) { YR_LOG("[ssrlit] addTarget prepass\n"); return false; }
                surfaceCopy = Graphics::createColorCopyTarget(prepass, 0, CopyTargetKind::BUFFER);
                depthCopy = Graphics::createDepthCopyTarget(prepass, CopyTargetKind::BUFFER);
                // SSAO(_ao 길)
                if (withAo) {
                    AmbientOcclusionInput in;
                    in.depth = prepass.depthTarget();
                    in.normal = prepass.colorTarget(0);
                    in.motion = prepass.colorTarget(1);
                    if (!ao.create() || !ao.setInput(in)) { YR_LOG("[ssrlit] AmbientOcclusion (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                    view.setAmbientOcclusion(&ao);
                    ao.setPredecessor(0, prepassNode.get());
                }
                // 프로브
                if (probes) {
                    accel.setGeometryAccess(SceneGeometryAccess::POOL);
                    if (!accel.setScene(&scene)) { YR_LOG("[ssrlit] SceneAccelBuilder::setScene\n"); return false; }
                    view.setProbeGI(&probe);
                    ProbeGIInput pin;
                    pin.depth = prepass.depthTarget();
                    pin.normal = prepass.colorTarget(0);
                    pin.encoding = ProbeNormalEncoding::OCTAHEDRAL;
                    if (!probe.setInput(pin) || !probe.setAccel(&accel)) { YR_LOG("[ssrlit] ProbeGI setInput / setAccel\n"); return false; }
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
                if (!pointSampler) { YR_LOG("[ssrlit] blit shaders\n"); return false; }
                RenderPassCreationOptions ro;
                ro.width = W;
                ro.height = H;
                ro.color[0].format = TextureFormat::RGBA16_FLOAT;
                ro.color[0].sampledAfter = true;
                ro.color[0].copySource = true;
                // 켬·끔 패스(끔 결과가 SSR 의 history 라 SSR 보다 먼저 만듦)
                if (!(deferred ? buildDeferred(ro) : buildForward(ro, prepass))) { return false; }
                // 피라미드·SSR
                if (!pyramid.create(DepthPyramidReduce::NEAREST) || !pyramid.setSource(prepass.depthTarget())) {
                    YR_LOG("[ssrlit] pyramid (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                pyramid.setPredecessor(0, prepassNode.get());
                ScreenSpaceReflectionInput rin;
                rin.pyramid = &pyramid;
                rin.surface = prepass.colorTarget(0);
                rin.motion = prepass.colorTarget(1);
                rin.history = offNode->getPass().colorTarget(0);
                if (!ssr.create() || !ssr.setInput(rin)) { YR_LOG("[ssrlit] ScreenSpaceReflection (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                view.setScreenSpaceReflection(&ssr);
                ssr.setPredecessor(0, &pyramid);
                ssr.setPredecessor(1, offNode.get());
                if (deferred && !finishDeferred()) { return false; }
                onNode->setPredecessor(4, &ssr);
                // 반사·가림을 옮기는 패스
                RenderPass ssrShow = Graphics::createRenderPass(ro);
                if (!ssrShow) { YR_LOG("[ssrlit] show pass\n"); return false; }
                ssrShowNode = makeUnique<PassGraph>(ssrShow);
                ssrShowRecorder.owner = this;
                ssrShowRecorder.which = 1;
                ssrShowNode->setRecorder(&ssrShowRecorder);
                ssrShowNode->setPredecessor(0, &ssr);
                ssrShowPipeline = makePipeline(blitFrag, ssrShow);
                ssrShowSet = makeSet(blitFrag, ssr.output());
                ssrCopy = Graphics::createColorCopyTarget(ssrShow, 0, CopyTargetKind::BUFFER);
                if (withAo) {
                    RenderPass aoShow = Graphics::createRenderPass(ro);
                    if (!aoShow) { YR_LOG("[ssrlit] AO show pass\n"); return false; }
                    aoShowNode = makeUnique<PassGraph>(aoShow);
                    aoShowRecorder.owner = this;
                    aoShowRecorder.which = 3;
                    aoShowNode->setRecorder(&aoShowRecorder);
                    aoShowNode->setPredecessor(0, &ao);
                    aoShowPipeline = makePipeline(showFrag, aoShow);
                    aoShowSet = makeSet(showFrag, ao.output());
                    aoCopy = Graphics::createColorCopyTarget(aoShow, 0, CopyTargetKind::BUFFER);
                    if (!aoShowPipeline || !aoShowSet || !aoCopy) { YR_LOG("[ssrlit] AO show\n"); return false; }
                }
                onCopy = Graphics::createColorCopyTarget(onNode->getPass(), 0, CopyTargetKind::BUFFER);
                offCopy = Graphics::createColorCopyTarget(offNode->getPass(), 0, CopyTargetKind::BUFFER);
                if (!ssrShowPipeline || !ssrShowSet || !surfaceCopy || !depthCopy || !onCopy || !offCopy || !ssrCopy) {
                    YR_LOG("[ssrlit] show / copy targets (result %u)\n", unsigned(Graphics::lastResult()));
                    return false;
                }
                // 블록 타깃: 켬 결과
                targetPipeline = makePipeline(blitFrag, target.getPass());
                targetSet = makeSet(blitFrag, onNode->getPass().colorTarget(0));
                if (!targetPipeline || !targetSet) { YR_LOG("[ssrlit] target blit\n"); return false; }
                target.setPredecessor(0, onNode.get());
                target.setPredecessor(1, offNode.get());
                target.setPredecessor(2, ssrShowNode.get());
                if (aoShowNode) { target.setPredecessor(3, aoShowNode.get()); }
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                if (frame == FRAME) {
                    prepassNode->copyColorAfter(0, surfaceCopy);
                    prepassNode->copyDepthAfter(depthCopy);
                    onNode->copyColorAfter(0, onCopy);
                    offNode->copyColorAfter(0, offCopy);
                    ssrShowNode->copyColorAfter(0, ssrCopy);
                    if (aoShowNode) { aoShowNode->copyColorAfter(0, aoCopy); }
                    pending = aoShowNode ? 6 : 5;
                }
                else if (frame == FRAME + 1) {
                    Graphics::readback(surfaceCopy, onSurface, this);
                    Graphics::readback(depthCopy, onDepth, this);
                    Graphics::readback(onCopy, onOn, this);
                    Graphics::readback(offCopy, onOff, this);
                    Graphics::readback(ssrCopy, onSsr, this);
                    if (aoShowNode) { Graphics::readback(aoCopy, onAo, this); }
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
                if (depth.empty() || surface.empty() || on.empty() || off.empty() || refl.empty() || (withAo && occ.empty())) { YR_LOG("[ssrlit] readback missing\n"); return false; }
                const float base = deferred ? srgbRound(BASE) : BASE;
                const float g = 1.0f / std::tan(FOV * 0.5f), aspect = float(W) / float(H);
                uint32_t drawn = 0, checked = 0, bad = 0, effect = 0;
                float worst = 0.0f;
                for (uint32_t i = 0; i < W * H; ++i) {
                    if (!(depth[i] > 0.0f)) { continue; }
                    ++drawn;
                    const uint32_t x = i % W, y = i / W;
                    // v = 카메라 쪽(픽셀 광선의 반대), n = 표면 법선(팔면체)
                    float dx = ((float(x) + 0.5f) * 2.0f / float(W) - 1.0f) * aspect / g, dy = (1.0f - (float(y) + 0.5f) * 2.0f / float(H)) / g, dz = 1.0f;
                    const float dl = std::sqrt(dx * dx + dy * dy + dz * dz);
                    const float vx = -dx / dl, vy = -dy / dl, vz = -dz / dl;
                    float nx = surface[i * 4], ny = surface[i * 4 + 1], nz = 1.0f - std::fabs(nx) - std::fabs(ny);
                    if (nz < 0.0f) {
                        const float ox = nx, oy = ny;
                        nx = (1.0f - std::fabs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
                        ny = (1.0f - std::fabs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
                    }
                    const float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
                    nx /= nl; ny /= nl; nz /= nl;
                    const float nv = std::fmax(nx * vx + ny * vy + nz * vz, 0.0f);
                    const float rDot = -(nx * vx + ny * vy + nz * vz);   // r = −v − 2 (n·−v) n
                    const float ry = -vy - 2.0f * rDot * ny;
                    const float fr = std::pow(1.0f - nv, 5.0f);
                    const float a = refl[i * 4 + 3];
                    const float o = withAo ? occ[i] : 1.0f;
                    const float tn = ny * 0.5f + 0.5f, tr = ry * 0.5f + 0.5f;
                    const bool full = a >= 0.999f;
                    if (probes && !full) {   // 프로브 대체는 CPU 가 모름: 켬 ≥ 끔
                        for (int c = 0; c < 3; ++c) {
                            if (on[i * 4 + c] < off[i * 4 + c] - 0.004f) { ++bad; break; }
                        }
                        continue;
                    }
                    ++checked;
                    bool pixelBad = false;
                    for (int c = 0; c < 3; ++c) {
                        const float f0 = 0.04f + (base - 0.04f) * METALLIC;
                        const float fresnel = f0 + (std::fmax(1.0f - ROUGHNESS, f0) - f0) * fr;
                        const float hemiN = GROUND[c] + (SKY[c] - GROUND[c]) * tn, hemiR = GROUND[c] + (SKY[c] - GROUND[c]) * tr;
                        const float fallback = probes ? 0.0f : hemiR * o;
                        const float want = off[i * 4 + c] - (withAo ? (1.0f - o) * hemiN * base : 0.0f) + fresnel * (refl[i * 4 + c] + (1.0f - a) * fallback);
                        const float e = std::fabs(on[i * 4 + c] - want);
                        worst = e > worst ? e : worst;
                        if (e > 0.006f + 0.004f * std::fmax(std::fabs(off[i * 4 + c]), std::fabs(want))) { pixelBad = true; }
                    }
                    if (pixelBad) {
                        if (bad < 3) { YR_LOG("[ssrlit] pixel (%u, %u): on %.4f off %.4f reflection %.4f a %.3f\n", x, y, on[i * 4 + 1], off[i * 4 + 1], refl[i * 4 + 1], a); }
                        ++bad;
                    }
                    if (a > 0.5f && on[i * 4 + 1] - off[i * 4 + 1] > 0.05f) { ++effect; }
                }
                const bool ok = drawn > W * H / 2 && checked >= 1000 && bad <= W * H / 1000 && effect >= 500 && flagOk;
                YR_LOG("[ssrlit] %s%s%s: drawn %u, checked %u, over tolerance %u (max %.5f), reflected and brighter %u, flags %s — %s\n",
                       deferred ? "deferred" : "forward", probes ? " probes" : "", withAo ? " ao" : "", drawn, checked, bad, worst, effect, flagOk ? "ok" : "WRONG",
                       ok ? "ok" : "FAIL");
                return ok;
            }

        private:
            /// 안 패스(반사 옮기기 1 · 끔 판 반구 누적 옮기기 2 · 가림 옮기기 3)의 기록 콜백.
            struct Recorder final : PassRecorder {
                SsrLitBlock* owner = nullptr;
                uint32_t which = 0;
                void record(RenderPass& pass) override {
                    DrawItem d;
                    d.pipeline = which == 1 ? &owner->ssrShowPipeline : which == 3 ? &owner->aoShowPipeline : &owner->accumPipeline;
                    d.sets[0] = which == 1 ? &owner->ssrShowSet : which == 3 ? &owner->aoShowSet : &owner->accumSet;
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
                // 켬은 선행 깊이를 빌리고(shareFrom·LOAD, 불투명 EQUAL), 끔은 자기 깊이(CLEAR)에 끔 판의 깊이 선행 + 불투명(ssaolit 과 같음 — 한 깊이를
                // 두 패스가 빌리면 앞 패스의 깊이 store 기본 DISCARD 를 D3D12 가 실제로 버림).
                RenderPassCreationOptions mo = ro;
                mo.depth.format = TextureFormat::D32_FLOAT;
                mo.depth.load = LoadOp::LOAD;
                mo.depth.shareFrom = prepass;
                RenderPass onPass = Graphics::createRenderPass(mo);
                RenderPassCreationOptions fo = ro;
                fo.depth.format = TextureFormat::D32_FLOAT;
                RenderPass offPass = onPass ? Graphics::createRenderPass(fo) : RenderPass();
                if (!offPass) { YR_LOG("[ssrlit] forward passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                onNode = makeUnique<PassGraph>(onPass);
                offNode = makeUnique<PassGraph>(offPass);
                const ScenePass onKind = litOn.opaque(), offKinds[2] = { litOff.depthPrepass(), litOff.opaque() };
                for (uint32_t i = 0; i < QUADS; ++i) {
                    if (!items[i].setPassMaterial(offKinds[0], &matOff) || !items[i].setPassMaterial(offKinds[1], &matOff)) { YR_LOG("[ssrlit] setPassMaterial\n"); return false; }
                }
                if (!view.addTarget(onNode.get(), 0, &onKind, 1) || !view.addTarget(offNode.get(), 0, offKinds, 2)) { YR_LOG("[ssrlit] addTarget main\n"); return false; }
                if (withAo) { onNode->setPredecessor(1, &ao); }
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
                co.color[3].store = StoreOp::STORE;
                co.color[3].sampledAfter = true;   // 금속도(합성이 읽음)
                co.depth.format = TextureFormat::D32_FLOAT;
                co.depth.sampledAfter = true;
                co.subpassCount = 2;
                co.subpasses[0].colorMask = 0xFu;
                co.subpasses[0].depth = SubpassDepth::READ_WRITE;
                co.subpasses[1].colorMask = 0x1u;
                co.subpasses[1].inputMask = 0xEu;
                co.subpasses[1].depth = SubpassDepth::INPUT;
                chain = Graphics::createRenderPassChain(co);
                if (!chain) { YR_LOG("[ssrlit] chain (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                gbufferNode = makeUnique<SubpassGraph>(chain, 0);
                lightingNode = makeUnique<SubpassGraph>(chain, 1);
                const ScenePass gk = litOn.gbuffer();
                if (!view.addTarget(gbufferNode.get(), 0, &gk, 1) || !deferredLight.create(litOn)) { YR_LOG("[ssrlit] G buffer\n"); return false; }
                deferredLight.setView(&view, 0);
                if (!deferredLight.setTarget(lightingNode.get(), 0)) { return false; }
                lightingNode->setPredecessor(1, gbufferNode.get());
                RenderPass onPass = Graphics::createRenderPass(ro);
                RenderPass offPass = onPass ? Graphics::createRenderPass(ro) : RenderPass();
                if (!offPass) { YR_LOG("[ssrlit] deferred passes\n"); return false; }
                onNode = makeUnique<PassGraph>(onPass);
                offNode = makeUnique<PassGraph>(offPass);
                // 끔
                if (probes) {
                    if (!indirect.create(litOn) || !indirect.setSources(chain.colorTarget(0), chain.colorTarget(1), chain.colorTarget(2), chain.depthTarget())) {
                        YR_LOG("[ssrlit] ProbeIndirectLighting\n");
                        return false;
                    }
                    indirect.setView(&view, 0);
                    if (!indirect.setTarget(offNode.get(), 0)) { return false; }
                    offNode->setPredecessor(1, &probe);
                }
                else {
                    accumPipeline = makePipeline(blitFrag, offPass);
                    accumSet = makeSet(blitFrag, chain.colorTarget(0));
                    if (!accumPipeline || !accumSet) { YR_LOG("[ssrlit] accumulation blit\n"); return false; }
                    accumRecorder.owner = this;
                    accumRecorder.which = 2;
                    offNode->setRecorder(&accumRecorder);
                }
                offNode->setPredecessor(2, lightingNode.get());
                return true;
            }

            /// 켬: 합성(SSR 이 있어야 반사를 넘김).
            bool finishDeferred() {
                const bool createOk = composite.create(litOn);
                if (!createOk || composite.isProbes() != probes
                    || !composite.setSources(chain.colorTarget(0), chain.colorTarget(1), chain.colorTarget(2), chain.depthTarget(), withAo ? ao.output() : Texture(),
                                             chain.colorTarget(3), ssr.output())) {
                    YR_LOG("[ssrlit] ScreenSpaceComposite (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                composite.setView(&view, 0);
                if (!composite.setTarget(onNode.get(), 0)) { return false; }
                if (withAo) { onNode->setPredecessor(1, &ao); }
                onNode->setPredecessor(2, lightingNode.get());
                if (probes) { onNode->setPredecessor(3, &probe); }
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
                    YR_LOG("[ssrlit] %s readback: result %u format %u\n", what, unsigned(r.result), unsigned(r.format));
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
                SsrLitBlock* self = static_cast<SsrLitBlock*>(user);
                --self->pending;
                readRgba16(r, self->W, self->H, &self->on, "on");
            }

            static void onOff(const ReadbackResult& r, void* user) {
                SsrLitBlock* self = static_cast<SsrLitBlock*>(user);
                --self->pending;
                readRgba16(r, self->W, self->H, &self->off, "off");
            }

            static void onSsr(const ReadbackResult& r, void* user) {
                SsrLitBlock* self = static_cast<SsrLitBlock*>(user);
                --self->pending;
                readRgba16(r, self->W, self->H, &self->refl, "reflection");
            }

            static void onSurface(const ReadbackResult& r, void* user) {
                SsrLitBlock* self = static_cast<SsrLitBlock*>(user);
                --self->pending;
                readRgba16(r, self->W, self->H, &self->surface, "surface");
            }

            static void onAo(const ReadbackResult& r, void* user) {
                SsrLitBlock* self = static_cast<SsrLitBlock*>(user);
                --self->pending;
                Array<float> rgba;
                if (!readRgba16(r, self->W, self->H, &rgba, "occlusion")) { return; }
                self->occ = Array<float>(size_t(self->W) * self->H);
                for (size_t i = 0; i < self->occ.size(); ++i) { self->occ[i] = rgba[i * 4]; }
            }

            static void onDepth(const ReadbackResult& r, void* user) {
                SsrLitBlock* self = static_cast<SsrLitBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::D32_FLOAT) {
                    YR_LOG("[ssrlit] depth readback: result %u format %u\n", unsigned(r.result), unsigned(r.format));
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                self->depth = Array<float>(size_t(self->W) * self->H);
                for (uint32_t y = 0; y < self->H; ++y) std::memcpy(&self->depth[size_t(y) * self->W], p + size_t(y) * r.rowBytes, size_t(self->W) * 4);
            }

            PassGraph* node = nullptr;
            uint32_t W = 0, H = 0, pending = 0;
            bool deferred = false, probes = false, withAo = false, skipped = false, flagOk = false;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam, lightT;
            Transform3D<> places[QUADS];
            SceneLight<> light;
            LitPipeline litOn, litOff;
            LitMaterial matOn, matOff;
            Mesh meshes[QUADS];
            RenderItem3D<> items[QUADS];
            UniquePtr<PassGraph> prepassNode, onNode, offNode, ssrShowNode, aoShowNode;
            CopyTarget surfaceCopy, depthCopy, onCopy, offCopy, ssrCopy, aoCopy;
            AmbientOcclusion ao;
            DepthPyramid pyramid;
            ScreenSpaceReflection ssr;
            ProbeGI probe;
            SceneAccelBuilder accel;
            RenderPassChain chain;
            UniquePtr<SubpassGraph> gbufferNode, lightingNode;
            DeferredLighting deferredLight;
            ProbeIndirectLighting indirect;
            ScreenSpaceComposite composite;
            ShaderModule vert, blitFrag, showFrag;
            Sampler pointSampler;
            Pipeline targetPipeline, ssrShowPipeline, aoShowPipeline, accumPipeline;
            ShaderResourceSet targetSet, ssrShowSet, aoShowSet, accumSet;
            Recorder ssrShowRecorder, aoShowRecorder, accumRecorder;
            Array<float> depth, surface, on, off, refl, occ;   // 읽은 행 순서
        };
    }

    GpuTestBlock* createSsrLitBlock() { return new SsrLitBlock; }
}
