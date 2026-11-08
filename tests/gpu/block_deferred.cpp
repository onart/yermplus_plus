// deferred·deferred_tm 블록(spec-06f S7d): LitPipeline::gbufferChainOptions 로 만든 빌트인 사슬 전체(G 버퍼 → 조명 → forward 전용·반투명
// → (HDR) 톤 매핑 서브패스)와 forward(lit 깊이 선행·불투명·반투명 → (HDR) ToneMapper)로 같은 장면을 그려, 찍는 패스의 왼쪽 절반(사슬 결과)과
// 오른쪽 절반(forward 결과)을 비교합니다. 두 절반 다 톤 매핑된 RGBA8_SRGB 입니다. deferred 는 LitOutput::HDR(사슬 결과 = 첨부 1),
// deferred_tm 은 TONEMAPPED(서브패스 셋, 사슬 결과 = 첨부 0).
// 장면: lighting 블록(block_lighting.cpp)과 같은 바닥 + 상자 넷 + 빛·스폿 그림자에, 조각 셰이더를 바꾼 SOLID 상자 하나(빌트인 forward 조각
// 셰이더를 "윗단 셰이더"로 줌 — G 버퍼에 못 담아 forward 전용 종류로 그려짐)와 반투명 판 하나(BLENDED, 알파 0.5, 상자 앞)를 더합니다.
// 환경 변수: YR_LIGHT_CLUSTERS=1 이면 두 보기 다 빛 클러스터를 켬(forward+ 판). YR_SHADOWOFF=1 이면 아틀라스를 주지 않음.
// 검사: 성분마다 8비트 |차| ≤ 3, 넘는 픽셀 ≤ 0.1%(실루엣 가장자리), 그려진 픽셀이 넉넉히 있음.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/math/yr_projection.h"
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
                    v->camera.attachTo(&cam);
                    v->setPerspective(0.9f, 0.1f, 100.0f);
                    v->setExposure(0.8f);
                }
                for (ToneMapper* t : { &chainTone, &forwardTone }) { t->setExposure(0.8f); }
                cam.setLocalPosition(vec3(0, 2.0f, -1.0f));
                cam.setLocalRotation(quat::rotation(vec3(1, 0, 0), 0.3f));
                scene.setAmbient(vec3(0.08f, 0.09f, 0.12f), vec3(0.03f, 0.02f, 0.015f));
                vec3 d(0.5f, -0.7f, 0.4f); d = d / d.length();
                dirT.setLocalRotation(fromZ(d));
                dir.setType(LightType::DIRECTIONAL); dir.setIntensity(1.2f); dir.setColor(vec3(1.0f, 0.95f, 0.85f));
                dir.source.attachTo(&dirT);
                pointT[0].setLocalPosition(vec3(-2.6f, 1.2f, 5.2f));
                pointT[1].setLocalPosition(vec3(1.8f, 1.0f, 9.0f));
                const vec3 pc[2] = { vec3(1.0f, 0.5f, 0.3f), vec3(0.3f, 0.6f, 1.0f) };
                for (int i = 0; i < 2; ++i) {
                    point[i].setType(LightType::POINT); point[i].setRange(6.0f); point[i].setIntensity(5.0f); point[i].setColor(pc[i]);
                    point[i].source.attachTo(&pointT[i]);
                }
                const vec3 sp(-4.0f, 3.5f, 4.0f);
                vec3 sd = vec3(0.5f, -0.6f, 8.5f) - sp; sd = sd / sd.length();
                spotT.setLocalPosition(sp);
                spotT.setLocalRotation(fromZ(sd));
                spot.setType(LightType::SPOT); spot.setRange(16.0f); spot.setIntensity(45.0f); spot.setSpotAngles(0.35f, 0.55f);
                spot.setColor(vec3(0.9f, 1.0f, 0.7f));
                spot.source.attachTo(&spotT);
                for (SceneLight<>* l : { &dir, &point[0], &point[1], &spot }) { scene.addLight(l); }
                spotView.addScene(&scene);
                spotView.setLightsEnabled(false);
                spotView.camera.attachTo(&spotT);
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
                if (W < 64 || H < 64 || (W & 1u)) { std::printf("[deferred] size must be at least 64x64 with an even width\n"); return false; }
                half = W / 2;
                const bool hdr = output == LitOutput::HDR;
                const TextureFormat accum = hdr ? TextureFormat::RGBA16_FLOAT : TextureFormat::RGBA8_SRGB;
                if (hdr && !Graphics::supportsFormat(accum, FormatUsage::COLOR_TARGET)) {
                    std::printf("[deferred] RGBA16_FLOAT color target unsupported\n");
                    return false;
                }
                if (!buildScene() || !buildShadow()) { return false; }

                // ---- deferred: 빌트인 사슬 ----
                const RenderPassChainCreationOptions co = lit.gbufferChainOptions(half, H);
                chain = Graphics::createRenderPassChain(co);
                if (!chain) { std::printf("[deferred] chain (%u, reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                std::printf("[deferred] chain merged %u, subpasses %u, clusters %u (storage %u)\n", unsigned(chain.merged()), co.subpassCount,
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
                    std::printf("[deferred] addTarget(SubpassGraph)\n");
                    return false;
                }
                if (!lighting.create(lit)) { std::printf("[deferred] DeferredLighting::create\n"); return false; }
                lighting.setView(&deferredView, 0);
                if (!lighting.setTarget(subNodes[LitPipeline::LIGHTING_SUBPASS].get(), 0)) { return false; }
                if (hdr && (!chainTone.create() || !chainTone.setTarget(subNodes[LitPipeline::TONEMAP_SUBPASS].get(), 0))) {
                    std::printf("[deferred] chain ToneMapper\n");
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
                if (!fp) { std::printf("[deferred] forward pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                forwardNode = std::make_unique<PassGraph>(fp);
                forwardNode->setPredecessor(-5, &atlasNode);
                if (!forwardView.addTarget(forwardNode.get(), 0, lit.passes(), LitPipeline::PASS_COUNT)) { std::printf("[deferred] forward addTarget\n"); return false; }
                GfxGraph* forwardLast = forwardNode.get();
                Texture forwardResult = fp.colorTarget(0);
                if (hdr) {
                    RenderPassCreationOptions lo;
                    lo.width = half;
                    lo.height = H;
                    lo.color[0].format = TextureFormat::RGBA8_SRGB;
                    lo.color[0].sampledAfter = true;
                    RenderPass lp = Graphics::createRenderPass(lo);
                    if (!lp) { std::printf("[deferred] forward LDR pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                    ldrNode = std::make_unique<PassGraph>(lp);
                    forwardHdr = fp.colorTarget(0);
                    if (!forwardTone.create() || !forwardTone.setSource(&forwardHdr) || !forwardTone.setTarget(ldrNode.get(), 0)) {
                        std::printf("[deferred] forward ToneMapper\n");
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
                if (!blitSet) { std::printf("[deferred] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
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
                    std::printf("[deferred] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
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
                std::printf("[deferred] frame %u (%s, clusters %u): over tolerance %u of %u (allow %u, first %u,%u), max |diff| %d, lit %u\n",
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
            Transform3D<> cam, dirT, pointT[2], spotT;
            SceneLight<> dir, point[2], spot;
            LitPipeline lit;
            LitMaterial mats[7];
            ShaderModule customFs[4];   // 보통·sRGB·forward+ 보통·forward+ sRGB
            Mesh floorMesh, boxMesh, paneMesh;
            Transform3D<> floorT, boxT[5], paneT;
            RenderItem3D<> floorItem, boxItem[5], paneItem;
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

            static quat fromZ(const vec3& d) {
                const vec3 z(0, 0, 1);
                const vec3 axis(z.y * d.z - z.z * d.y, z.z * d.x - z.x * d.z, z.x * d.y - z.y * d.x);
                const float s = axis.length(), c = z.dot(d);
                if (s < 1e-6f) { return quat(); }
                return quat::rotation(axis / s, std::atan2(s, c));
            }

            static Mesh makeQuads(const vec3* centers, const vec3* us, const vec3* vs, const vec3* ns, int faces) {
                struct V { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                std::vector<V> vtx;
                std::vector<uint16_t> idx;
                for (int f = 0; f < faces; ++f) {
                    const vec3 c = centers[f], u = us[f], v = vs[f], n = ns[f];
                    const vec3 corner[4] = { c - u - v, c + u - v, c + u + v, c - u + v };   // (b − a) × (c − a) 가 바깥 법선
                    const uint16_t b = uint16_t(vtx.size());
                    for (int i = 0; i < 4; ++i) { vtx.push_back({ corner[i].x, corner[i].y, corner[i].z, n.x, n.y, n.z, float(i == 1 || i == 2), float(i >= 2), 0, 0, 0, 1 }); }
                    const uint16_t q[6] = { b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3) };
                    idx.insert(idx.end(), q, q + 6);
                }
                MeshCreationOptions mo;
                mo.vertices = vtx.data(); mo.vertexCount = uint32_t(vtx.size()); mo.vertexStride = sizeof(V);
                mo.indices = idx.data(); mo.indexCount = uint32_t(idx.size()); mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }

            void place(RenderItem3D<>& it, Transform3D<>& t, const Mesh& m, uint32_t count, const vec3& at, const vec3& half_, LitMaterial* material) {
                t.setLocalPosition(at);
                it.setLocalAABB(AABB3D(vec4(-half_.x, -half_.y, -half_.z, 0), vec4(half_.x, half_.y, half_.z, 0)));
                it.setMotion(SceneMotion::STATIC);
                it.setMaterial(material);
                SceneGeometry g; g.mesh = m; g.count = count;
                it.setGeometry(g);
                it.source.attachTo(&t);
                scene.add(&it);
            }

            /// 스폿 그림자 칸 하나(아틀라스 전체).
            bool buildShadow() {
                RenderPassCreationOptions ao;
                ao.width = 1024; ao.height = 1024;
                ao.depth.format = TextureFormat::D32_FLOAT;
                ao.depth.sampledAfter = true;
                ao.depth.store = StoreOp::STORE;
                RenderPass ap = Graphics::createRenderPass(ao);
                if (!ap) { std::printf("[deferred] atlas pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                atlasNode.setPass(ap);
                atlasTex = ap.depthTarget();
                const ScenePass sk = lit.shadow();
                bool ok = atlas.setTarget(&atlasNode, 1, &sk, 1) && atlas.addView(&spotView, 10, 0.0f, 0.0f, 1024.0f, 1024.0f);
                ShadowSlot slot;
                cmat4 inv;
                spotT.getGlobalTransform().affineInverse(&inv);
                slot.viewProj = spotProjection * inv;
                slot.rect = vec4(0.0f, 0.0f, 1.0f, 1.0f);
                ok = ok && spot.setShadow(&slot, 1, 0.03f, 0.0f);
                if (!ok) { std::printf("[deferred] shadow setup\n"); return false; }
                const char* off = std::getenv("YR_SHADOWOFF");
                if (!(off && off[0] == '1')) {
                    deferredView.setShadowAtlas(&atlasTex);
                    forwardView.setShadowAtlas(&atlasTex);
                }
                return true;
            }

            bool buildScene() {
                if (!lit.create(output)) { std::printf("[deferred] LitPipeline::create\n"); return false; }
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
                    if (!customFs[i]) { std::printf("[deferred] custom fragment %d (%u)\n", i, unsigned(Graphics::lastResult())); return false; }
                }
                struct M { vec4 base; float metal, rough; vec3 emissive; };
                const M ms[7] = {
                    { vec4(0.7f, 0.7f, 0.65f, 1), 0.0f, 0.8f, vec3(0, 0, 0) },        // 바닥
                    { vec4(0.9f, 0.2f, 0.15f, 1), 0.0f, 0.35f, vec3(0, 0, 0) },
                    { vec4(0.95f, 0.8f, 0.4f, 1), 1.0f, 0.25f, vec3(0, 0, 0) },        // 금속
                    { vec4(0.2f, 0.5f, 0.9f, 1), 0.3f, 0.6f, vec3(0.6f, 0.3f, 0.1f) }, // 방출
                    { vec4(0.6f, 0.9f, 0.5f, 1), 0.0f, 0.1f, vec3(0, 0, 0) },          // 매끈
                    { vec4(0.8f, 0.4f, 0.9f, 1), 0.5f, 0.4f, vec3(0, 0, 0) },          // forward 전용(윗단 셰이더)
                    { vec4(0.3f, 0.9f, 0.9f, 0.5f), 0.0f, 0.3f, vec3(0, 0, 0) },       // 반투명 판
                };
                bool ok = true;
                for (int i = 0; i < 7; ++i) {
                    if (i == 5) {
                        ok = ok && mats[i].create(lit, LitMode::SOLID, &customFs[0], hdr ? nullptr : &customFs[1],
                                                  storage ? &customFs[2] : nullptr, storage && !hdr ? &customFs[3] : nullptr);
                    }
                    else { ok = ok && mats[i].create(lit, i == 6 ? LitMode::BLENDED : LitMode::SOLID); }
                    ok = ok && mats[i].setBaseColor(ms[i].base) && mats[i].setMetallic(ms[i].metal)
                        && mats[i].setRoughness(ms[i].rough) && mats[i].setEmissive(ms[i].emissive);
                }
                {
                    const vec3 c(0, 0, 0), u(0, 0, 15), v(10, 0, 0), n(0, 1, 0);
                    floorMesh = makeQuads(&c, &u, &v, &n, 1);
                }
                {
                    const vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1), h(0.6f, 0.6f, 0.6f);
                    const vec3 ns[6] = { X, X * -1.0f, Y, Y * -1.0f, Z, Z * -1.0f };
                    const vec3 us[6] = { Y * h.y, Z * h.z, Z * h.z, X * h.x, X * h.x, Y * h.y };
                    const vec3 vs[6] = { Z * h.z, Y * h.y, X * h.x, Z * h.z, Y * h.y, X * h.x };
                    const vec3 cs[6] = { X * h.x, X * -h.x, Y * h.y, Y * -h.y, Z * h.z, Z * -h.z };
                    boxMesh = makeQuads(cs, us, vs, ns, 6);
                }
                {
                    const vec3 c(0, 0, 0), u(0, 0.7f, 0), v(0.9f, 0, 0), n(0, 0, -1);   // 카메라(-Z 쪽)를 봄
                    paneMesh = makeQuads(&c, &u, &v, &n, 1);
                }
                if (!ok || !floorMesh || !boxMesh || !paneMesh) { std::printf("[deferred] materials or meshes (%u)\n", unsigned(Graphics::lastResult())); return false; }
                place(floorItem, floorT, floorMesh, 6, vec3(0, -0.6f, 10.0f), vec3(10, 0.01f, 15), &mats[0]);
                const vec3 at[5] = { vec3(-1.4f, 0.0f, 6.5f), vec3(0.2f, 0.0f, 8.0f), vec3(1.6f, 0.0f, 6.0f), vec3(-0.4f, 0.0f, 10.5f),
                                     vec3(2.6f, 0.0f, 9.0f) };
                for (int i = 0; i < 5; ++i) {
                    boxT[i].setLocalRotation(quat::rotation(vec3(0, 1, 0), 0.4f * float(i + 1)));
                    place(boxItem[i], boxT[i], boxMesh, 36, at[i], vec3(0.9f, 0.9f, 0.9f), &mats[1 + i]);
                }
                place(paneItem, paneT, paneMesh, 6, vec3(-0.6f, 0.2f, 4.6f), vec3(0.9f, 0.7f, 0.01f), &mats[6]);
                return true;
            }
        };
    }

    GpuTestBlock* createDeferredBlock() { return new DeferredBlock(LitOutput::HDR); }
    GpuTestBlock* createDeferredTonemappedBlock() { return new DeferredBlock(LitOutput::TONEMAPPED); }
}
