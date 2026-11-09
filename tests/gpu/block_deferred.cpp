// deferred·deferred_tm 블록(spec-06f S7d): LitPipeline::gbufferChainOptions 로 만든 빌트인 사슬 전체(G 버퍼 → 조명 → forward 전용·반투명
// → (HDR) 톤 매핑 서브패스)와 forward(lit 깊이 선행·불투명·반투명 → (HDR) ToneMapper)로 같은 장면을 그려, 찍는 패스의 왼쪽 절반(사슬 결과)과
// 오른쪽 절반(forward 결과)을 비교합니다. 두 절반 다 톤 매핑된 RGBA8_SRGB 입니다. deferred 는 LitOutput::HDR(사슬 결과 = 첨부 1),
// deferred_tm 은 TONEMAPPED(서브패스 셋, 사슬 결과 = 첨부 0).
// 장면: lighting 블록(block_lighting.cpp)과 같은 바닥 + 상자 넷 + 빛·스폿 그림자에, 조각 셰이더를 바꾼 SOLID 상자 하나(빌트인 forward 조각
// 셰이더를 "윗단 셰이더"로 줌 — G 버퍼에 못 담아 forward 전용 종류로 그려짐)와 반투명 판 하나(BLENDED, 알파 0.5, 상자 앞)를 더합니다.
// 장면은 장 파일 tests/gpu/stages/deferred.yrstage(spec-12 J3, 팩 yr_gputest_stages)를 놓아 만듭니다(옮기기 전 코드 배치와 이미지 차 0).
// 환경 변수: YR_LIGHT_CLUSTERS=1 이면 두 보기 다 빛 클러스터를 켬(forward+ 판). YR_SHADOWOFF=1 이면 아틀라스를 주지 않음.
// 검사: 성분마다 8비트 |차| ≤ 3, 넘는 픽셀 ≤ 0.1%(실루엣 가장자리), 그려진 픽셀이 넉넉히 있음.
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
#include "scene/lit_frag_yrsh.h"
#include "scene/lit_tonemap_frag_yrsh.h"
#include "scene/lit_tonemap_srgb_frag_yrsh.h"
#include "scene/lit_cluster_frag_yrsh.h"
#include "scene/lit_cluster_tonemap_frag_yrsh.h"
#include "scene/lit_cluster_tonemap_srgb_frag_yrsh.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace yr {
    namespace {
        class DeferredBlock final : public GpuTestBlock, public PassRecorder {
        public:
            explicit DeferredBlock(LitOutput o) : output(o) {
                const char* cl = std::getenv("YR_LIGHT_CLUSTERS");
                clusters = cl && cl[0] == '1';
                for (View3D* v : { &deferredView, &forwardView }) {
                    v->addScene(&scene);
                    v->setExposure(0.8f);
                }
                for (ToneMapper* t : { &chainTone, &forwardTone }) { t->setExposure(0.8f); }
                scene.setAmbient(vec3(0.08f, 0.09f, 0.12f), vec3(0.03f, 0.02f, 0.015f));
                spotView.addScene(&scene);
                spotView.setLightsEnabled(false);
                spotProjection = perspective<cmat4>(1.2f, 1.0f, 0.5f, 16.0f, ClipConvention::STANDARD);
                spotView.setProjectionMatrix(spotProjection);
            }
            ~DeferredBlock() override {
                if (target) { target->setRecorder(nullptr); }
                if (subNodes[LitPipeline::GBUFFER_SUBPASS]) { deferredView.removeTarget(subNodes[LitPipeline::GBUFFER_SUBPASS].get()); }
                if (subNodes[LitPipeline::FORWARD_SUBPASS]) { deferredView.removeTarget(subNodes[LitPipeline::FORWARD_SUBPASS].get()); }
                forwardView.removeTarget(forwardNode.get());
                lighting.clearTarget();
                chainTone.clearTarget();
                forwardTone.clearTarget();
                atlas.clearTarget();
                stage.unload();
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_SRGB;
                return po;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (W < 64 || H < 64 || (W & 1u)) { YR_LOG("[deferred] size must be at least 64x64 with an even width\n"); return false; }
                half = W / 2;
                const bool hdr = output == LitOutput::HDR;
                const TextureFormat accum = hdr ? TextureFormat::RGBA16_FLOAT : TextureFormat::RGBA8_SRGB;
                if (hdr && !Graphics::supportsFormat(accum, FormatUsage::COLOR_TARGET)) {
                    YR_LOG("[deferred] RGBA16_FLOAT color target unsupported\n");
                    return false;
                }
                if (!buildScene() || !buildShadow()) { return false; }

                // ---- deferred: 빌트인 사슬 ----
                const RenderPassChainCreationOptions co = lit.gbufferChainOptions(half, H);
                chain = Graphics::createRenderPassChain(co);
                if (!chain) { YR_LOG("[deferred] chain (%u, reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                YR_LOG("[deferred] chain merged %u, subpasses %u, clusters %u (storage %u)\n", unsigned(chain.merged()), co.subpassCount,
                            unsigned(clusters), unsigned(Graphics::supports(GfxFeature::STORAGE_BUFFER)));
                for (uint32_t k = 0; k < co.subpassCount; ++k) {
                    subNodes[k] = std::make_unique<SubpassGraph>(chain, k);
                    if (k > 0) { subNodes[k]->setPredecessor(1, subNodes[k - 1].get()); }   // 서브패스 순서(키 0 은 보기·패스 기록자)
                }
                lastSub = subNodes[co.subpassCount - 1].get();
                const ScenePass gk = lit.gbuffer();
                const ScenePass fk[2] = { lit.forwardOnly(), lit.transparent() };
                if (!deferredView.addTarget(subNodes[LitPipeline::GBUFFER_SUBPASS].get(), 0, &gk, 1) ||
                    !deferredView.addTarget(subNodes[LitPipeline::FORWARD_SUBPASS].get(), 0, fk, 2)) {
                    YR_LOG("[deferred] addTarget(SubpassGraph)\n");
                    return false;
                }
                if (!lighting.create(lit)) { YR_LOG("[deferred] DeferredLighting::create\n"); return false; }
                lighting.setView(&deferredView, 0);
                if (!lighting.setTarget(subNodes[LitPipeline::LIGHTING_SUBPASS].get(), 0)) { return false; }
                if (hdr && (!chainTone.create() || !chainTone.setTarget(subNodes[LitPipeline::TONEMAP_SUBPASS].get(), 0))) {
                    YR_LOG("[deferred] chain ToneMapper\n");
                    return false;
                }
                subNodes[0]->setPredecessor(-5, &atlasNode);

                // ---- forward: 깊이 선행 → 불투명 → 반투명 (→ HDR 이면 ToneMapper) ----
                RenderPassCreationOptions fo;
                fo.width = half;
                fo.height = H;
                fo.color[0].format = accum;
                fo.color[0].sampledAfter = true;
                fo.depth.format = TextureFormat::D32_FLOAT;
                RenderPass fp = Graphics::createRenderPass(fo);
                if (!fp) { YR_LOG("[deferred] forward pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                forwardNode = std::make_unique<PassGraph>(fp);
                forwardNode->setPredecessor(-5, &atlasNode);
                if (!forwardView.addTarget(forwardNode.get(), 0, lit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[deferred] forward addTarget\n"); return false; }
                GfxGraph* forwardLast = forwardNode.get();
                Texture forwardResult = fp.colorTarget(0);
                if (hdr) {
                    RenderPassCreationOptions lo;
                    lo.width = half;
                    lo.height = H;
                    lo.color[0].format = TextureFormat::RGBA8_SRGB;
                    lo.color[0].sampledAfter = true;
                    RenderPass lp = Graphics::createRenderPass(lo);
                    if (!lp) { YR_LOG("[deferred] forward LDR pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                    ldrNode = std::make_unique<PassGraph>(lp);
                    forwardHdr = fp.colorTarget(0);
                    if (!forwardTone.create() || !forwardTone.setSource(&forwardHdr) || !forwardTone.setTarget(ldrNode.get(), 0)) {
                        YR_LOG("[deferred] forward ToneMapper\n");
                        return false;
                    }
                    ldrNode->setPredecessor(1, forwardNode.get());
                    forwardLast = ldrNode.get();
                    forwardResult = lp.colorTarget(0);
                }
                if (clusters) {
                    deferredView.setLightClustersEnabled(true);
                    forwardView.setLightClustersEnabled(true);
                }

                // ---- 찍는 패스: 왼쪽 = 사슬 결과, 오른쪽 = forward ----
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
                const Texture results[2] = { chain.colorTarget(hdr ? 1 : 0), forwardResult };
                const Texture* list[2] = { &results[0], &results[1] };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[deferred] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                node.setRecorder(this);
                node.setPredecessor(0, lastSub);   // 사슬 전부가 사이에 다른 노드 없이 돈 다음
                node.setPredecessor(1, forwardLast);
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
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_SRGB) {
                    YR_LOG("[deferred] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                uint32_t over = 0, lit_ = 0, firstX = 0, firstY = 0;
                int worst = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < half; ++x) {
                        const uint8_t* a = p + (size_t(y) * W + x) * 4;
                        const uint8_t* b = a + size_t(half) * 4;
                        int pixelWorst = 0;
                        bool any = false;
                        for (int c = 0; c < 3; ++c) {
                            pixelWorst = std::max(pixelWorst, std::abs(int(a[c]) - int(b[c])));
                            any = any || b[c] > 8;
                        }
                        lit_ += any ? 1u : 0u;
                        if (pixelWorst > 3 && over++ == 0) { firstX = x; firstY = y; }
                        worst = std::max(worst, pixelWorst);
                    }
                }
                const uint32_t total = half * H, allow = total / 1000;
                YR_LOG("[deferred] frame %u (%s, clusters %u): over tolerance %u of %u (allow %u, first %u,%u), max |diff| %d, lit %u\n",
                            frame, output == LitOutput::HDR ? "HDR" : "TONEMAPPED", unsigned(clusters), over, total, allow, firstX, firstY, worst, lit_);
                return over <= allow && lit_ > total / 4;
            }

        private:
            LitOutput output;
            bool clusters = false;
            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, half = 0;
            View3D deferredView, forwardView;
            Scene3D<> scene;
            LitPipeline lit;
            ShaderModule customFs[4];   // 보통·sRGB·forward+ 보통·forward+ sRGB
            // 장(소멸 차례: 장 → 맥락 → 등록표 → 관리자 — 놓인 부품은 수거 때 풀 칸·애셋 참조를 놓음)
            StageTestMaterialContext materialContext;
            std::unique_ptr<AssetManager> assets;
            StageRegistry registry;
            StageSceneContext stageContext{ &scene };
            Stage stage;
            Transform3D<>* spotT = nullptr;
            SceneLight<>* spot = nullptr;
            DeferredLighting lighting;
            ToneMapper chainTone, forwardTone;
            RenderPassChain chain;
            std::unique_ptr<SubpassGraph> subNodes[4];
            SubpassGraph* lastSub = nullptr;
            std::unique_ptr<PassGraph> forwardNode, ldrNode;
            Texture forwardHdr;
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
                if (!ap) { YR_LOG("[deferred] atlas pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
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
                if (!ok) { YR_LOG("[deferred] shadow setup\n"); return false; }
                const char* off = std::getenv("YR_SHADOWOFF");
                if (!(off && off[0] == '1')) {
                    deferredView.setShadowAtlas(&atlasTex);
                    forwardView.setShadowAtlas(&atlasTex);
                }
                return true;
            }

            bool buildScene() {
                if (!lit.create(output)) { YR_LOG("[deferred] LitPipeline::create\n"); return false; }
                const bool hdr = output == LitOutput::HDR;
                // "윗단 셰이더": 빌트인 forward 조각 셰이더를 그대로 줌(조각 셰이더를 바꾼 SOLID 라 forward 전용 종류로 그려짐)
                const unsigned char* data[4] = { hdr ? lit_frag_yrsh : lit_tonemap_frag_yrsh, lit_tonemap_srgb_frag_yrsh,
                                                 hdr ? lit_cluster_frag_yrsh : lit_cluster_tonemap_frag_yrsh, lit_cluster_tonemap_srgb_frag_yrsh };
                const size_t size[4] = { hdr ? lit_frag_yrsh_size : lit_tonemap_frag_yrsh_size, lit_tonemap_srgb_frag_yrsh_size,
                                         hdr ? lit_cluster_frag_yrsh_size : lit_cluster_tonemap_frag_yrsh_size, lit_cluster_tonemap_srgb_frag_yrsh_size };
                const bool storage = Graphics::supports(GfxFeature::STORAGE_BUFFER);
                for (int i = 0; i < 4; ++i) {
                    if ((i & 1) && hdr) { continue; }   // HDR 은 sRGB 판 없음
                    if (i >= 2 && !storage) { continue; }
                    ShaderModuleCreationOptions sm;
                    sm.data = data[i];
                    sm.size = size[i];
                    customFs[i] = Graphics::createShaderModule(sm);
                    if (!customFs[i]) { YR_LOG("[deferred] custom fragment %d (%u)\n", i, unsigned(Graphics::lastResult())); return false; }
                }
                // 장(머티리얼은 시험 머티리얼 글, CUSTOM 은 위의 윗단 셰이더)
                static bool attached = false;   // 팩은 떼지 않으므로 한 번
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[deferred] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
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
                materialContext.custom[0] = &customFs[0];
                materialContext.custom[1] = hdr ? nullptr : &customFs[1];
                materialContext.custom[2] = storage ? &customFs[2] : nullptr;
                materialContext.custom[3] = storage && !hdr ? &customFs[3] : nullptr;
                if (!assets->addLoader<StageTestMaterial>(&materialContext) || !stageContext.registerParts<StageTestMaterial>(registry)) {
                    YR_LOG("[deferred] stage loaders\n");
                    return false;
                }
                if (!stage.loadSync(*assets, "stages/deferred.yrstage", registry) || stage.failures() != 0) {
                    YR_LOG("[deferred] stage state %u failures %u reason %u result %u detail %u\n", unsigned(stage.state()), stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                const auto cam = stage.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                const auto st = stage.find(StageKey("spot")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                const auto sl = stage.find(StageKey("spot")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
                if (!cam || !st || !sl || !cam->applyTo(deferredView) || !cam->applyTo(forwardView)) { YR_LOG("[deferred] stage camera or spot\n"); return false; }
                spotT = st->transform;
                spot = sl->light;
                spotView.camera.attachTo(spotT);
                const StageSceneContext::Stats ss = stageContext.stats();
                if (ss.itemsRegistered != 7 || ss.lightsRegistered != 4) { YR_LOG("[deferred] stage items %u lights %u\n", ss.itemsRegistered, ss.lightsRegistered); return false; }
                return true;
            }
        };
    }

    GpuTestBlock* createDeferredBlock() { return new DeferredBlock(LitOutput::HDR); }
    GpuTestBlock* createDeferredTonemappedBlock() { return new DeferredBlock(LitOutput::TONEMAPPED); }
}
