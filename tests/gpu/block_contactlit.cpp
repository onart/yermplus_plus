// contactlit 블록(spec-09c RT4f): 접촉 그림자를 읽는 쪽 — forward Lit 의 접촉 판(LitScreenSpace::CONTACT_SHADOW, AO·SSR 과 함께면 그 조합 판)·deferred
// 조명의 접촉 판(DeferredLighting, 사슬 나눔 — yr_lit.h 머리말 "접촉 판 deferred"). 환경 YR_CONTACTLIT 로 길을 고릅니다: forward(기본)·deferred·
// forward_probe·forward_ao·deferred_ao·forward_ao_ssr. 크기 256x144, 찍는 프레임 8.
//   장면  ssaolit 블록과 같은 바닥·벽·상자 둘, 방향광 하나(BY_TYPE → 채널 0, X 축 3π/4 — 아래·카메라 쪽으로, 세기 1.5, 그림자 칸 없음 — 그림자 맵
//         가시성 1), 반구 환경광 0(간접광이 0 이라 켬 = 접촉 × 끔 이 정확히 성립). 머티리얼 기본색 0.8·금속도 0·거칠기 0.5(≥ SSR 문턱 0.4 — SSR 판은
//         반사 0·대체 0 이라 항이 0)·양면. 프로브 길만 간접광(프로브 GI)이 있음.
//   노드  forward  깊이·표면·모션 선행(depthSurfaceMotionPrepass) → ContactShadow(입력 = 선행 깊이·색 0, OCTAHEDRAL, 기본 손잡이에 길이 0.5·두께 0.2)
//                  [→ AO(같은 선행)] [→ DepthPyramid(NEAREST) → SSR(history = 끔 결과)] [프로브 길은 ProbeGI]. 켬 = 화면 공간 판 LitPipeline 의 opaque
//                  (선행 깊이 shareFrom·LOAD), 끔 = 화면 공간 없는 LitPipeline 의 깊이 선행 + opaque(자기 깊이, setPassMaterial).
//         deferred G 버퍼 패스(gbufferPassOptions — _ao 길은 gbufferMotionPassOptions) → ContactShadow(입력 = G 버퍼 깊이·첨부 2, GBUFFER) [→ AO(같은
//                  입력 + 첨부 3 의 GB 모션)] → 조명 패스(DeferredLighting 접촉 판, 누적 shareFrom·LOAD) → 켬 = 누적을 옮긴 것(_ao 길은
//                  ScreenSpaceComposite — 환경광 0 이라 누적 그대로). 끔 = forward 끔과 같은 패스.
//         마스크(ContactShadow::output)도 RGBA16F 패스에 옮겨 읽습니다.
//   기준  프레임 8 에 켬·끔·마스크·깊이를 읽어 그린 픽셀(깊이 > 0)마다 v = 마스크 채널 0:
//           프로브 밖  켬 = v × 끔. 차 > 0.002 + 0.002 × |끔|(deferred 는 G 버퍼 반올림이라 0.006 + 0.01 × |끔|)인 픽셀이 0.1 % 이하.
//           프로브 길  v = 1 이면 켬 = 끔(같은 허용), v = 0 이면 켬 ≤ 끔 + 0.002(직접광만 빠짐 — 간접광은 CPU 가 모름).
//         뜻: v = 0 이고 끔 G > 0.05 이고 끔 − 켬 > 0.03 인 픽셀이 100 이상, 채널 0 이 아닌 채널은 모두 1.
//   알려진 빈틈 빛에 그림자 칸이 없어 yrShadow 의 칸 수 & 7(접촉 채널 비트 거르기)은 보지 않음(돌연변이 C11, 사용자 2026-11-20).
//   건너뜀 프로브 길은 RAY_QUERY·프로브가 없는 백엔드에서, deferred 는 WebGPU 에서 notImplemented(ssrlit 과 같음).
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_ambient_occlusion.h"
#include "../../src/scene/yr_contact_shadow.h"
#include "../../src/scene/yr_depth_pyramid.h"
#include "../../src/scene/yr_screen_reflection.h"
#include "../../src/scene/yr_probe_gi.h"
#include "subpass_full_vert_yrsh.h"
#include "ssaolit_blit_frag_yrsh.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        constexpr float PI = 3.14159265358979f;
        constexpr float FOV = 60.0f * PI / 180.0f, NEAR_Z = 0.1f, FAR_Z = 100.0f, EYE_Y = 1.6f;
        constexpr float BASE = 0.8f, METALLIC = 0.0f, ROUGHNESS = 0.5f;
        constexpr uint32_t QUADS = 10, FRAME = 8;

        struct V3 {
            float x = 0, y = 0, z = 0;
            V3() = default;
            V3(float a, float b, float c) : x(a), y(b), z(c) {}
        };

        class ContactLitBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ContactLitBlock() {
                view.addScene(&scene);
                view.camera.attachTo(&cam);
                view.setPerspective(FOV, NEAR_Z, FAR_Z);
                cam.setLocalPosition(vec3(0.0f, EYE_Y, 0.0f));
            }
            ~ContactLitBlock() override {
                view.setContactShadow(nullptr);
                view.setScreenSpaceReflection(nullptr);
                view.setAmbientOcclusion(nullptr);
                view.setProbeGI(nullptr);
                probe.setAccel(nullptr);
                if (prepassNode) { view.removeTarget(prepassNode.get()); }
                if (onNode && !deferred) { view.removeTarget(onNode.get()); }
                if (offNode) { view.removeTarget(offNode.get()); }
                if (gbufferNode) { view.removeTarget(gbufferNode.get()); }
                composite.clearTarget();
                deferredLight.clearTarget();
                if (onNode && onNode->getRecorder() == &accumRecorder) { onNode->setRecorder(nullptr); }
                if (maskShowNode) { maskShowNode->setRecorder(nullptr); }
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
                if (W != 256 || H != 144) { YR_LOG("[contactlit] size must be 256x144\n"); return false; }
                const char* mode = std::getenv("YR_CONTACTLIT");
                const char* m = mode ? mode : "forward";
                deferred = std::strncmp(m, "deferred", 8) == 0;
                probes = std::strcmp(m, "forward_probe") == 0;
                withAo = std::strcmp(m, "forward_ao") == 0 || std::strcmp(m, "deferred_ao") == 0 || std::strcmp(m, "forward_ao_ssr") == 0;
                withSsr = std::strcmp(m, "forward_ao_ssr") == 0;
                if (!probes && !withAo && std::strcmp(m, "forward") != 0 && std::strcmp(m, "deferred") != 0) { YR_LOG("[contactlit] unknown YR_CONTACTLIT=%s\n", m); return false; }
                YR_LOG("[contactlit] mode %s\n", m);
                if (!Graphics::supportsFormat(TextureFormat::RG16_FLOAT, FormatUsage::COLOR_TARGET)) { YR_LOG("[contactlit] RG16_FLOAT is not a color target here\n"); return false; }
                if (deferred && std::strcmp(backendName(), "webgpu") == 0) {
                    YR_LOG("[contactlit] deferred skipped on webgpu (depth as a plain texture)\n");
                    GpuTest::notImplemented("webgpu_depth_texture");
                    skipped = true;
                    return true;
                }
                const LitIndirectMode indirectMode = probes ? LitIndirectMode::PROBES : LitIndirectMode::AMBIENT;
                if (probes) {
                    if (!probe.create(ProbeGIOptions())) {
                        YR_LOG("[contactlit] ProbeGI::create failed (result %u reason %u) — skipped\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        if (Graphics::supports(GfxFeature::COMPUTE) && Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D)) { return false; }
                        if (!Graphics::supports(GfxFeature::COMPUTE)) { GpuTest::skipped("COMPUTE"); }
                        if (!Graphics::supports(GfxFeature::STORAGE_TEXTURE_3D)) { GpuTest::skipped("STORAGE_TEXTURE_3D"); }
                        skipped = true;
                        return true;
                    }
                    if (!Graphics::supports(GfxFeature::RAY_QUERY)) { YR_LOG("[contactlit] no RAY_QUERY — skipped\n"); GpuTest::skipped("RAY_QUERY"); skipped = true; return true; }
                }
                BitFlags<LitScreenSpace> effects(LitScreenSpace::CONTACT_SHADOW);
                if (withAo) { effects |= LitScreenSpace::AMBIENT_OCCLUSION; }
                if (withSsr) { effects |= LitScreenSpace::REFLECTION; }
                const BitFlags<LitExtraKind> extras = deferred ? (withAo ? BitFlags<LitExtraKind>(LitExtraKind::GBUFFER_MOTION) : BitFlags<LitExtraKind>())
                                                               : BitFlags<LitExtraKind>(LitExtraKind::SURFACE_MOTION_PREPASS);
                if (!litOn.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, indirectMode, extras, effects)
                    || !litOff.create(LitOutput::HDR, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT, indirectMode)) {
                    YR_LOG("[contactlit] LitPipeline::create (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                for (LitMaterial* mat : { &matOn, &matOff }) {
                    if (!mat->create(mat == &matOn ? litOn : litOff, LitMode::SOLID) || !mat->setDoubleSided(true) || !mat->setBaseColor(vec4(BASE, BASE, BASE, 1))
                        || !mat->setMetallic(METALLIC) || !mat->setRoughness(ROUGHNESS)) {
                        YR_LOG("[contactlit] material\n");
                        return false;
                    }
                }
                flagOk = litOn.getScreenSpace() == effects && matOn.usesScreenSpaceViewSet(litOn.opaque()) == effects
                    && !matOn.usesScreenSpaceViewSet(litOn.gbuffer()).any() && !matOff.usesScreenSpaceViewSet(litOff.opaque()).any();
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
                if (!ok || q != QUADS) { YR_LOG("[contactlit] meshes\n"); return false; }
                scene.setAmbient(vec3(0, 0, 0), vec3(0, 0, 0));
                lightT.setLocalRotation(quat::rotation(vec3(1, 0, 0), PI * 0.75f));
                light.setType(LightType::DIRECTIONAL);
                light.setIntensity(1.5f);
                light.setColor(vec3(1, 1, 1));
                light.source.attachTo(&lightT);
                scene.addLight(&light);
                // 옮기는 셰이더·샘플러
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                ShaderModuleCreationOptions fo{ ssaolit_blit_frag_yrsh, ssaolit_blit_frag_yrsh_size };
                blitFrag = vert ? Graphics::createShaderModule(fo) : ShaderModule();
                SamplerCreationOptions sa;
                sa.magFilter = sa.minFilter = sa.mipFilter = Filter::NEAREST;
                pointSampler = blitFrag ? Graphics::createSampler(sa) : Sampler();
                if (!pointSampler) { YR_LOG("[contactlit] blit shaders\n"); return false; }
                RenderPassCreationOptions ro;
                ro.width = W;
                ro.height = H;
                ro.color[0].format = TextureFormat::RGBA16_FLOAT;
                ro.color[0].sampledAfter = true;
                ro.color[0].copySource = true;
                if (!contact.create()) { YR_LOG("[contactlit] ContactShadow::create (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                contact.setLength(0.5f);
                contact.setThickness(0.2f);
                // 끔(모든 길 같음: forward 끔 판, 자기 깊이)
                RenderPassCreationOptions fo2 = ro;
                fo2.depth.format = TextureFormat::D32_FLOAT;
                RenderPass offPass = Graphics::createRenderPass(fo2);
                if (!offPass) { YR_LOG("[contactlit] off pass\n"); return false; }
                offNode = makeUnique<PassGraph>(offPass);
                const ScenePass offKinds[2] = { litOff.depthPrepass(), litOff.opaque() };
                for (uint32_t i = 0; i < QUADS; ++i) {
                    if (!items[i].setPassMaterial(offKinds[0], &matOff) || !items[i].setPassMaterial(offKinds[1], &matOff)) { YR_LOG("[contactlit] setPassMaterial\n"); return false; }
                }
                if (!view.addTarget(offNode.get(), 0, offKinds, 2)) { YR_LOG("[contactlit] addTarget off\n"); return false; }
                if (!(deferred ? buildDeferred(ro) : buildForward(ro))) { return false; }
                view.setContactShadow(&contact);
                // 마스크를 옮기는 패스
                RenderPass maskShow = Graphics::createRenderPass(ro);
                if (!maskShow) { YR_LOG("[contactlit] mask show pass\n"); return false; }
                maskShowNode = makeUnique<PassGraph>(maskShow);
                maskRecorder.owner = this;
                maskRecorder.which = 1;
                maskShowNode->setRecorder(&maskRecorder);
                maskShowNode->setPredecessor(0, &contact);
                maskPipeline = makePipeline(maskShow);
                maskSet = makeSet(contact.output());
                maskCopy = Graphics::createColorCopyTarget(maskShow, 0, CopyTargetKind::BUFFER);
                onCopy = Graphics::createColorCopyTarget(onNode->getPass(), 0, CopyTargetKind::BUFFER);
                offCopy = Graphics::createColorCopyTarget(offNode->getPass(), 0, CopyTargetKind::BUFFER);
                if (!maskPipeline || !maskSet || !maskCopy || !onCopy || !offCopy || !depthCopy) {
                    YR_LOG("[contactlit] show / copy targets (result %u)\n", unsigned(Graphics::lastResult()));
                    return false;
                }
                targetPipeline = makePipeline(target.getPass());
                targetSet = makeSet(onNode->getPass().colorTarget(0));
                if (!targetPipeline || !targetSet) { YR_LOG("[contactlit] target blit\n"); return false; }
                target.setPredecessor(0, onNode.get());
                target.setPredecessor(1, offNode.get());
                target.setPredecessor(2, maskShowNode.get());
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                if (frame == FRAME) {
                    depthNode->copyDepthAfter(depthCopy);
                    onNode->copyColorAfter(0, onCopy);
                    offNode->copyColorAfter(0, offCopy);
                    maskShowNode->copyColorAfter(0, maskCopy);
                    pending = 4;
                }
                else if (frame == FRAME + 1) {
                    Graphics::readback(depthCopy, onDepth, this);
                    Graphics::readback(onCopy, onOn, this);
                    Graphics::readback(offCopy, onOff, this);
                    Graphics::readback(maskCopy, onMask, this);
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
                if (depth.empty() || on.empty() || off.empty() || mask.empty()) { YR_LOG("[contactlit] readback missing\n"); return false; }
                const float tolA = deferred ? 0.006f : 0.002f, tolB = deferred ? 0.01f : 0.002f;
                uint32_t drawn = 0, bad = 0, effect = 0, otherChannels = 0;
                float worst = 0.0f;
                for (uint32_t i = 0; i < W * H; ++i) {
                    if (!(depth[i] > 0.0f)) { continue; }
                    ++drawn;
                    const float v = mask[i * 4];
                    if (mask[i * 4 + 1] != 1.0f || mask[i * 4 + 2] != 1.0f || mask[i * 4 + 3] != 1.0f) { ++otherChannels; }
                    bool pixelBad = false;
                    for (int c = 0; c < 3; ++c) {
                        const float o = off[i * 4 + c], g = on[i * 4 + c];
                        if (probes && v < 0.5f) {
                            if (g > o + 0.002f) { pixelBad = true; }
                            continue;
                        }
                        const float want = probes ? o : v * o;
                        const float e = std::fabs(g - want);
                        worst = e > worst ? e : worst;
                        if (e > tolA + tolB * std::fabs(o)) { pixelBad = true; }
                    }
                    if (pixelBad) {
                        if (bad < 3) { YR_LOG("[contactlit] pixel (%u, %u): on %.4f off %.4f mask %.3f\n", i % W, i / W, on[i * 4 + 1], off[i * 4 + 1], v); }
                        ++bad;
                    }
                    if (v < 0.5f && off[i * 4 + 1] > 0.05f && off[i * 4 + 1] - on[i * 4 + 1] > 0.03f) { ++effect; }
                }
                const bool ok = drawn > W * H / 2 && bad <= W * H / 1000 && effect >= 100 && otherChannels == 0 && flagOk;
                YR_LOG("[contactlit] %s%s%s%s: drawn %u, over tolerance %u (max %.5f), contact-darkened %u, other channels not 1 %u, flags %s — %s\n",
                       deferred ? "deferred" : "forward", probes ? " probes" : "", withAo ? " ao" : "", withSsr ? " ssr" : "", drawn, bad, worst, effect,
                       otherChannels, flagOk ? "ok" : "WRONG", ok ? "ok" : "FAIL");
                return ok;
            }

        private:
            /// 안 패스(마스크 옮기기 1 · 조명 누적 옮기기 2)의 기록 콜백.
            struct Recorder final : PassRecorder {
                ContactLitBlock* owner = nullptr;
                uint32_t which = 0;
                void record(RenderPass& pass) override {
                    DrawItem d;
                    d.pipeline = which == 1 ? &owner->maskPipeline : &owner->accumPipeline;
                    d.sets[0] = which == 1 ? &owner->maskSet : &owner->accumSet;
                    d.count = 3;
                    pass.record(d);
                }
            };

            Pipeline makePipeline(const RenderPass& pass) const {
                PipelineCreationOptions sp;
                sp.vertexShader = &vert;
                sp.fragmentShader = &blitFrag;
                sp.cullMode = Culling::NONE;
                sp.depthStencil.depthTest = false;
                sp.depthStencil.depthWrite = false;
                sp.targets = pass.targetLayout();
                return Graphics::createPipeline(sp);
            }

            ShaderResourceSet makeSet(const Texture& t) const {
                const Texture* ts[1] = { &t };
                const Sampler* ss[1] = { &pointSampler };
                ShaderResourceSetCreationOptions s;
                s.shader = &blitFrag;
                s.set = 0;
                s.textures = ts;
                s.textureCount = 1;
                s.samplers = ss;
                s.samplerCount = 1;
                return Graphics::createShaderResourceSet(s);
            }

            bool buildForward(const RenderPassCreationOptions& ro) {
                RenderPassCreationOptions po;
                po.width = W;
                po.height = H;
                po.color[0].format = TextureFormat::RGBA16_FLOAT;
                po.color[0].sampledAfter = true;
                po.color[1].format = TextureFormat::RG16_FLOAT;
                po.color[1].sampledAfter = true;
                po.depth.format = TextureFormat::D32_FLOAT;
                po.depth.store = StoreOp::STORE;
                po.depth.sampledAfter = true;
                po.depth.copySource = true;
                RenderPass prepass = Graphics::createRenderPass(po);
                if (!prepass) { YR_LOG("[contactlit] prepass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                prepassNode = makeUnique<PassGraph>(prepass);
                const ScenePass preKind = litOn.depthSurfaceMotionPrepass();
                if (!view.addTarget(prepassNode.get(), 0, &preKind, 1)) { YR_LOG("[contactlit] addTarget prepass\n"); return false; }
                depthNode = prepassNode.get();
                depthCopy = Graphics::createDepthCopyTarget(prepass, CopyTargetKind::BUFFER);
                ContactShadowInput cin;
                cin.depth = prepass.depthTarget();
                cin.normal = prepass.colorTarget(0);
                if (!contact.setInput(cin)) { YR_LOG("[contactlit] ContactShadow::setInput\n"); return false; }
                contact.setPredecessor(0, prepassNode.get());
                if (withAo) {
                    AmbientOcclusionInput in;
                    in.depth = prepass.depthTarget();
                    in.normal = prepass.colorTarget(0);
                    in.motion = prepass.colorTarget(1);
                    if (!ao.create() || !ao.setInput(in)) { YR_LOG("[contactlit] AmbientOcclusion (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                    view.setAmbientOcclusion(&ao);
                    ao.setPredecessor(0, prepassNode.get());
                }
                if (probes) {
                    accel.setGeometryAccess(SceneGeometryAccess::POOL);
                    if (!accel.setScene(&scene)) { YR_LOG("[contactlit] SceneAccelBuilder::setScene\n"); return false; }
                    view.setProbeGI(&probe);
                    ProbeGIInput pin;
                    pin.depth = prepass.depthTarget();
                    pin.normal = prepass.colorTarget(0);
                    pin.encoding = ProbeNormalEncoding::OCTAHEDRAL;
                    if (!probe.setInput(pin) || !probe.setAccel(&accel)) { YR_LOG("[contactlit] ProbeGI setInput / setAccel\n"); return false; }
                    probe.setPredecessor(0, prepassNode.get());
                    probe.setPredecessor(1, &accel);
                    offNode->setPredecessor(2, &probe);
                }
                RenderPassCreationOptions mo = ro;
                mo.depth.format = TextureFormat::D32_FLOAT;
                mo.depth.load = LoadOp::LOAD;
                mo.depth.shareFrom = prepass;
                RenderPass onPass = Graphics::createRenderPass(mo);
                if (!onPass) { YR_LOG("[contactlit] on pass (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                onNode = makeUnique<PassGraph>(onPass);
                const ScenePass onKind = litOn.opaque();
                if (!view.addTarget(onNode.get(), 0, &onKind, 1)) { YR_LOG("[contactlit] addTarget on\n"); return false; }
                onNode->setPredecessor(1, &contact);
                if (withAo) { onNode->setPredecessor(2, &ao); }
                if (probes) { onNode->setPredecessor(3, &probe); }
                if (withSsr) {
                    if (!pyramid.create(DepthPyramidReduce::NEAREST) || !pyramid.setSource(prepass.depthTarget())) {
                        YR_LOG("[contactlit] pyramid (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        return false;
                    }
                    pyramid.setPredecessor(0, prepassNode.get());
                    ScreenSpaceReflectionInput rin;
                    rin.pyramid = &pyramid;
                    rin.surface = prepass.colorTarget(0);
                    rin.motion = prepass.colorTarget(1);
                    rin.history = offNode->getPass().colorTarget(0);
                    if (!ssr.create() || !ssr.setInput(rin)) { YR_LOG("[contactlit] ScreenSpaceReflection (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                    view.setScreenSpaceReflection(&ssr);
                    ssr.setPredecessor(0, &pyramid);
                    ssr.setPredecessor(1, offNode.get());
                    onNode->setPredecessor(4, &ssr);
                }
                return true;
            }

            bool buildDeferred(const RenderPassCreationOptions& ro) {
                RenderPassCreationOptions go = withAo ? litOn.gbufferMotionPassOptions(W, H) : litOn.gbufferPassOptions(W, H);
                go.depth.copySource = true;
                RenderPass gp = Graphics::createRenderPass(go);
                RenderPassCreationOptions lo;
                lo.width = W;
                lo.height = H;
                lo.color[0].format = TextureFormat::RGBA16_FLOAT;
                lo.color[0].load = LoadOp::LOAD;
                lo.color[0].sampledAfter = true;
                lo.color[0].shareFrom = gp;
                RenderPass lp = gp ? Graphics::createRenderPass(lo) : RenderPass();
                RenderPass onPass = lp ? Graphics::createRenderPass(ro) : RenderPass();
                if (!onPass) { YR_LOG("[contactlit] deferred passes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                gbufferNode = makeUnique<PassGraph>(gp);
                lightingNode = makeUnique<PassGraph>(lp);
                onNode = makeUnique<PassGraph>(onPass);
                depthNode = gbufferNode.get();
                depthCopy = Graphics::createDepthCopyTarget(gp, CopyTargetKind::BUFFER);
                const ScenePass gk = withAo ? litOn.gbufferMotion() : litOn.gbuffer();
                if (!view.addTarget(gbufferNode.get(), 0, &gk, 1)) { YR_LOG("[contactlit] addTarget G buffer\n"); return false; }
                ContactShadowInput cin;
                cin.depth = gp.depthTarget();
                cin.normal = gp.colorTarget(2);
                cin.encoding = ProbeNormalEncoding::GBUFFER;
                if (!contact.setInput(cin)) { YR_LOG("[contactlit] ContactShadow::setInput\n"); return false; }
                contact.setPredecessor(0, gbufferNode.get());
                const bool createOk = deferredLight.create(litOn);
                if (!createOk || !deferredLight.isContactShadow() || !deferredLight.setTarget(lightingNode.get(), 0)
                    || !deferredLight.setSources(gp.colorTarget(1), gp.colorTarget(2), gp.colorTarget(3), gp.depthTarget())) {
                    YR_LOG("[contactlit] DeferredLighting (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                deferredLight.setView(&view, 0);
                lightingNode->setPredecessor(1, &contact);
                lightingNode->setPredecessor(2, gbufferNode.get());
                if (withAo) {
                    AmbientOcclusionInput in;
                    in.depth = gp.depthTarget();
                    in.normal = gp.colorTarget(2);
                    in.encoding = ProbeNormalEncoding::GBUFFER;
                    in.motion = gp.colorTarget(3);
                    in.motionChannels = TemporalAAMotion::GB;
                    if (!ao.create() || !ao.setInput(in)) { YR_LOG("[contactlit] AmbientOcclusion (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                    view.setAmbientOcclusion(&ao);
                    ao.setPredecessor(0, gbufferNode.get());
                    if (!composite.create(litOn)
                        || !composite.setSources(gp.colorTarget(0), gp.colorTarget(1), gp.colorTarget(2), gp.depthTarget(), ao.output())) {
                        YR_LOG("[contactlit] ScreenSpaceComposite (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        return false;
                    }
                    composite.setView(&view, 0);
                    if (!composite.setTarget(onNode.get(), 0)) { return false; }
                    onNode->setPredecessor(1, &ao);
                }
                else {
                    accumPipeline = makePipeline(onPass);
                    accumSet = makeSet(gp.colorTarget(0));
                    if (!accumPipeline || !accumSet) { YR_LOG("[contactlit] accumulation blit\n"); return false; }
                    accumRecorder.owner = this;
                    accumRecorder.which = 2;
                    onNode->setRecorder(&accumRecorder);
                }
                onNode->setPredecessor(2, lightingNode.get());
                flagOk = flagOk && deferredLight.isContactShadow() && !deferredLight.isRayShadowMask();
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
                    YR_LOG("[contactlit] %s readback: result %u format %u\n", what, unsigned(r.result), unsigned(r.format));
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
                ContactLitBlock* self = static_cast<ContactLitBlock*>(user);
                --self->pending;
                readRgba16(r, self->W, self->H, &self->on, "on");
            }

            static void onOff(const ReadbackResult& r, void* user) {
                ContactLitBlock* self = static_cast<ContactLitBlock*>(user);
                --self->pending;
                readRgba16(r, self->W, self->H, &self->off, "off");
            }

            static void onMask(const ReadbackResult& r, void* user) {
                ContactLitBlock* self = static_cast<ContactLitBlock*>(user);
                --self->pending;
                readRgba16(r, self->W, self->H, &self->mask, "mask");
            }

            static void onDepth(const ReadbackResult& r, void* user) {
                ContactLitBlock* self = static_cast<ContactLitBlock*>(user);
                --self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != self->W || r.height != self->H || r.format != TextureFormat::D32_FLOAT) {
                    YR_LOG("[contactlit] depth readback: result %u format %u\n", unsigned(r.result), unsigned(r.format));
                    return;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                self->depth = Array<float>(size_t(self->W) * self->H);
                for (uint32_t y = 0; y < self->H; ++y) std::memcpy(&self->depth[size_t(y) * self->W], p + size_t(y) * r.rowBytes, size_t(self->W) * 4);
            }

            PassGraph* node = nullptr;
            PassGraph* depthNode = nullptr;   // 깊이를 읽는 패스(forward 선행·deferred G 버퍼)
            uint32_t W = 0, H = 0, pending = 0;
            bool deferred = false, probes = false, withAo = false, withSsr = false, skipped = false, flagOk = false;
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam, lightT;
            Transform3D<> places[QUADS];
            SceneLight<> light;
            LitPipeline litOn, litOff;
            LitMaterial matOn, matOff;
            Mesh meshes[QUADS];
            RenderItem3D<> items[QUADS];
            UniquePtr<PassGraph> prepassNode, onNode, offNode, maskShowNode, gbufferNode, lightingNode;
            CopyTarget depthCopy, onCopy, offCopy, maskCopy;
            ContactShadow contact;
            AmbientOcclusion ao;
            DepthPyramid pyramid;
            ScreenSpaceReflection ssr;
            ProbeGI probe;
            SceneAccelBuilder accel;
            DeferredLighting deferredLight;
            ScreenSpaceComposite composite;
            ShaderModule vert, blitFrag;
            Sampler pointSampler;
            Pipeline targetPipeline, maskPipeline, accumPipeline;
            ShaderResourceSet targetSet, maskSet, accumSet;
            Recorder maskRecorder, accumRecorder;
            Array<float> depth, on, off, mask;   // 읽은 행 순서
        };
    }

    GpuTestBlock* createContactLitBlock() { return new ContactLitBlock; }
}
