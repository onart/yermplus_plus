// lighting·lighting_tm 블록(spec-06f S7c): 같은 장면을 deferred(사슬: G 버퍼 → DeferredLighting, 깊이 입력)와 forward(lit 깊이 선행·불투명)로
// 그려, 찍는 패스의 왼쪽 절반(deferred 누적)과 오른쪽 절반(forward)을 비교합니다. lighting 은 LitOutput::HDR(RGBA16F, G 버퍼 쓰기가
// 환경광 + 방출, 조명 패스가 빛을 더함), lighting_tm 은 TONEMAPPED(RGBA8_SRGB 누적, 조명 패스가 다 셈해 톤 매핑).
// 장면은 장 파일 tests/gpu/stages/lighting.yrstage(spec-12 J3, 팩 yr_gputest_stages)를 놓아 만듭니다(옮기기 전 코드 배치와 이미지 차 0).
// 장면: 원근 카메라가 바닥 + 상자 넷(금속·거칠기·방출이 다름)을 봄. 방향광 + 점광 둘 + 스폿(그림자 칸 하나 — 아틀라스 1024², 상자 그림자가
// 바닥에 짐) + 반구 환경광(빛 32 이하). 두 보기가 같은 아틀라스를 읽고 아틀라스 노드가 G 버퍼·forward 노드의 선행입니다.
// 환경 변수: YR_LIGHT_CLUSTERS=1 이면 두 보기 다 빛 클러스터를 켬(forward+ 판 — 저장 버퍼가 없으면 블록 경로 그대로).
//   YR_SHADOWOFF=1 이면 아틀라스를 주지 않음(그림자가 실제로 지는지 켬·끔 이미지로 보는 데).
// 검사: 두 절반의 차가 G 버퍼 양자화 안(HDR: 성분마다 |차| ≤ 0.02 + 0.03 × 값, TONEMAPPED: 8비트 ≤ 3), 넘는 픽셀 ≤ 0.1%(실루엣
// 가장자리 — forward 의 깊이 선행 EQUAL 과 deferred 의 GREATER 가 같은 픽셀을 덮음), 그려진 픽셀이 넉넉히 있음.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/math/yr_projection.h"
#include "../../src/platform/yr_file.h"
#include "yr_gputest_stage_material.h"
#include "yr_gputest_stages_yrpack.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace yr {
    namespace {
        class LightingBlock final : public GpuTestBlock, public PassRecorder {
        public:
            explicit LightingBlock(LitOutput o) : output(o) {
                const char* cl = std::getenv("YR_LIGHT_CLUSTERS");
                clusters = cl && cl[0] == '1';
                for (View3D* v : { &deferredView, &forwardView }) {
                    v->addScene(&scene);
                    v->setExposure(0.8f);
                }
                scene.setAmbient(vec3(0.08f, 0.09f, 0.12f), vec3(0.03f, 0.02f, 0.015f));
                spotView.addScene(&scene);
                spotView.setLightsEnabled(false);
                spotProjection = perspective<cmat4>(1.2f, 1.0f, 0.5f, 16.0f, ClipConvention::STANDARD);
                spotView.setProjectionMatrix(spotProjection);
            }
            ~LightingBlock() override {
                if (target) { target->setRecorder(nullptr); }
                deferredView.removeTarget(gbufferNode.get());
                forwardView.removeTarget(forwardNode.get());
                lighting.clearTarget();
                atlas.clearTarget();
                stage.unload();
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = output == LitOutput::HDR ? TextureFormat::RGBA16_FLOAT : TextureFormat::RGBA8_SRGB;
                return po;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (W < 64 || H < 64 || (W & 1u)) { YR_LOG("[lighting] size must be at least 64x64 with an even width\n"); return false; }
                half = W / 2;
                const TextureFormat accum = passOptions().color[0].format;
                if (output == LitOutput::HDR && !Graphics::supportsFormat(accum, FormatUsage::COLOR_TARGET)) {
                    YR_LOG("[lighting] RGBA16_FLOAT color target unsupported\n");
                    return false;
                }
                if (!buildScene() || !buildShadow()) { return false; }

                // ---- deferred: 사슬(G 버퍼 → 조명), 누적만 사슬 뒤에 읽음 ----
                RenderPassChainCreationOptions co;
                co.width = half;
                co.height = H;
                co.color[0].format = accum;
                co.color[0].sampledAfter = true;
                co.color[1].format = TextureFormat::RGBA8_SRGB;
                co.color[1].store = StoreOp::DISCARD;
                co.color[2].format = TextureFormat::RGBA8_UNORM;
                co.color[2].store = StoreOp::DISCARD;
                co.color[3].format = TextureFormat::RGBA8_UNORM;
                co.color[3].store = StoreOp::DISCARD;
                co.depth.format = TextureFormat::D32_FLOAT;
                co.depth.store = StoreOp::DISCARD;
                co.subpassCount = 2;
                co.subpasses[0].colorMask = output == LitOutput::HDR ? 0xFu : 0xEu;
                co.subpasses[0].depth = SubpassDepth::READ_WRITE;
                co.subpasses[1].colorMask = 0x1u;
                co.subpasses[1].inputMask = 0xEu;
                co.subpasses[1].depth = SubpassDepth::INPUT;
                chain = Graphics::createRenderPassChain(co);
                if (!chain) { YR_LOG("[lighting] chain (%u, reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                YR_LOG("[lighting] chain merged %u, clusters %u (storage %u)\n", unsigned(chain.merged()), unsigned(clusters),
                            unsigned(Graphics::supports(GfxFeature::STORAGE_BUFFER)));
                gbufferNode = std::make_unique<SubpassGraph>(chain, 0);
                lightingNode = std::make_unique<SubpassGraph>(chain, 1);
                const ScenePass gk = lit.gbuffer();
                if (!deferredView.addTarget(gbufferNode.get(), 0, &gk, 1)) { YR_LOG("[lighting] addTarget(SubpassGraph)\n"); return false; }
                if (!lighting.create(lit)) { YR_LOG("[lighting] DeferredLighting::create\n"); return false; }
                lighting.setView(&deferredView, 0);
                if (!lighting.setTarget(lightingNode.get(), 0)) { return false; }
                lightingNode->setPredecessor(1, gbufferNode.get());
                gbufferNode->setPredecessor(-5, &atlasNode);   // 아틀라스를 그린 뒤(사슬 서브패스 앞이라 순서 규칙과 무관)

                // ---- forward: 깊이 선행 → 불투명 ----
                RenderPassCreationOptions fo;
                fo.width = half;
                fo.height = H;
                fo.color[0].format = accum;
                fo.color[0].sampledAfter = true;
                fo.depth.format = TextureFormat::D32_FLOAT;
                RenderPass fp = Graphics::createRenderPass(fo);
                if (!fp) { YR_LOG("[lighting] forward pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                forwardNode = std::make_unique<PassGraph>(fp);
                forwardNode->setPredecessor(-5, &atlasNode);
                if (!forwardView.addTarget(forwardNode.get(), 0, lit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[lighting] forward addTarget\n"); return false; }
                if (clusters) {
                    deferredView.setLightClustersEnabled(true);
                    forwardView.setLightClustersEnabled(true);
                }

                // ---- 찍는 패스: 왼쪽 = deferred 누적, 오른쪽 = forward ----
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
                const Texture results[2] = { chain.colorTarget(0), fp.colorTarget(0) };
                const Texture* list[2] = { &results[0], &results[1] };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[lighting] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                node.setRecorder(this);
                node.setPredecessor(0, lightingNode.get());   // 사슬(G 버퍼 → 조명)이 사이에 다른 노드 없이 돈 다음
                node.setPredecessor(1, forwardNode.get());
                return true;
            }

            void record(RenderPass& pass) override {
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
                const bool hdr = output == LitOutput::HDR;
                if (r.width != W || r.height != H || r.format != passOptions().color[0].format) {
                    YR_LOG("[lighting] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                auto value = [&](uint32_t x, uint32_t y, int c) -> float {
                    if (!hdr) { return float(p[(size_t(y) * W + x) * 4 + c]); }
                    uint16_t h; std::memcpy(&h, p + (size_t(y) * W + x) * 8 + c * 2, 2);
                    const uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
                    const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? INFINITY : std::ldexp(float(m | 1024u), int(e) - 25);
                    return s ? -v : v;
                };
                uint32_t over = 0, lit = 0, firstX = 0, firstY = 0;
                float worst = 0.0f, worstAbs = 0.0f;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < half; ++x) {
                        float pixelWorst = 0.0f;
                        bool any = false;
                        for (int c = 0; c < 3; ++c) {
                            const float a = value(x, y, c), b = value(x + half, y, c);
                            const float tol = hdr ? 0.02f + 0.03f * std::max(std::abs(a), std::abs(b)) : 3.0f;
                            pixelWorst = std::max(pixelWorst, std::abs(a - b) / tol);
                            worstAbs = std::max(worstAbs, std::abs(a - b));
                            any = any || b > (hdr ? 0.02f : 8.0f);
                        }
                        lit += any ? 1u : 0u;
                        if (pixelWorst > 1.0f && over++ == 0) { firstX = x; firstY = y; }
                        worst = std::max(worst, pixelWorst);
                    }
                }
                const uint32_t total = half * H, allow = total / 1000;
                YR_LOG("[lighting] frame %u (%s, clusters %u): over tolerance %u of %u (allow %u, first %u,%u), worst %.3g of tolerance, max |diff| %.4g, lit %u\n",
                            frame, hdr ? "HDR" : "TONEMAPPED", unsigned(clusters), over, total, allow, firstX, firstY, worst, worstAbs, lit);
                return over <= allow && lit > total / 4;
            }

        private:
            LitOutput output;
            bool clusters = false;
            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, half = 0;
            View3D deferredView, forwardView;
            Scene3D<> scene;
            LitPipeline lit;
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자 — 놓인 부품은 수거 때 풀 칸·애셋 참조를 놓음)
            StageTestMaterialContext materialContext;
            std::unique_ptr<AssetManager> assets;
            StageRegistry registry;
            StageSceneContext stageContext{ &scene };
            Stage stage;
            Transform3D<>* spotT = nullptr;
            SceneLight<>* spot = nullptr;
            DeferredLighting lighting;
            RenderPassChain chain;
            std::unique_ptr<SubpassGraph> gbufferNode, lightingNode;
            std::unique_ptr<PassGraph> forwardNode;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;
            PassGraph atlasNode{ RenderPass{} };
            ShadowAtlas atlas;
            View3D spotView;
            cmat4 spotProjection;
            Texture atlasTex;

            /// 스폿 그림자 칸 하나(아틀라스 전체).
            bool buildShadow() {
                RenderPassCreationOptions ao;
                ao.width = 1024; ao.height = 1024;
                ao.depth.format = TextureFormat::D32_FLOAT;
                ao.depth.sampledAfter = true;
                ao.depth.store = StoreOp::STORE;
                RenderPass ap = Graphics::createRenderPass(ao);
                if (!ap) { YR_LOG("[lighting] atlas pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                atlasNode.setPass(ap);
                atlasTex = ap.depthTarget();
                const ScenePass sk = lit.shadow();
                bool ok = atlas.setTarget(&atlasNode, 1, &sk, 1) && atlas.addView(&spotView, 10, 0.0f, 0.0f, 1024.0f, 1024.0f);
                ShadowSlot slot;
                cmat4 inv;
                spotT->getGlobalTransform().affineInverse(&inv);
                slot.viewProj = spotProjection * inv;
                slot.rect = vec4(0.0f, 0.0f, 1.0f, 1.0f);
                ok = ok && spot->setShadow(&slot, 1, 0.03f, 0.0f);
                if (!ok) { YR_LOG("[lighting] shadow setup\n"); return false; }
                const char* off = std::getenv("YR_SHADOWOFF");
                if (!(off && off[0] == '1')) {
                    deferredView.setShadowAtlas(&atlasTex);
                    forwardView.setShadowAtlas(&atlasTex);
                }
                return true;
            }

            /// 장 파일을 놓습니다(머티리얼은 시험 머티리얼 글). 카메라는 두 보기에, 스폿 Transform 은 그림자 보기에 겁니다.
            bool buildScene() {
                if (!lit.create(output)) { YR_LOG("[lighting] LitPipeline::create\n"); return false; }
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[lighting] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;
#else
                const uint32_t threads = 2;
#endif
                assets = std::make_unique<AssetManager>(threads);
                assets->addLoader<StageRecord>();
                materialContext.lit = &lit;
                if (!assets->addLoader<StageTestMaterial>(&materialContext) || !stageContext.registerParts<StageTestMaterial>(registry)) {
                    YR_LOG("[lighting] stage loaders\n");
                    return false;
                }
                if (!stage.loadSync(*assets, "stages/lighting.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[lighting] stage state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                const auto cam = stage.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                const auto st = stage.find(StageKey("spot")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                const auto sl = stage.find(StageKey("spot")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
                if (!cam || !st || !sl || !cam->applyTo(deferredView) || !cam->applyTo(forwardView)) { YR_LOG("[lighting] stage camera or spot\n"); return false; }
                spotT = st->transform;
                spot = sl->light;
                spotView.camera.attachTo(spotT);
                const StageSceneContext::Stats ss = stageContext.stats();
                if (ss.itemsRegistered != 5 || ss.lightsRegistered != 4) { YR_LOG("[lighting] stage items %u lights %u\n", ss.itemsRegistered, ss.lightsRegistered); return false; }
                return true;
            }
        };
    }

    GpuTestBlock* createLightingBlock() { return new LightingBlock(LitOutput::HDR); }
    GpuTestBlock* createLightingTonemappedBlock() { return new LightingBlock(LitOutput::TONEMAPPED); }
}
