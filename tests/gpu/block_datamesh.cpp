// datamesh 블록(spec-07b K6d Q9): 데이터 주도 파이프라인. mesh 블록의 F32 판(m/f)을 왼쪽은 빌트인 Lit 변환기(AssetLoader<LitMaterial>),
// 오른쪽은 Lit 을 기술 파일만으로 흉내 낸 데이터 파이프라인(AssetLoader<DataPipeline> → AssetLoader<DataMaterial>)으로 그립니다.
// 두 절반은 같은 LitPipeline(TONEMAPPED, forward)의 종류를 쓰고(기술의 pass 줄이 이름표 "lit.*" 로 빌트인 종류를 가리킴), 셰이더는 같은
// .yrsh 를 SHADER 애셋으로 넣은 것입니다(팩 gputest_mesh). 검사:
//   흉내    두 절반의 픽셀 차 0(바이트 같음), 오른쪽이 그려졌는가(지운 색이 아닌 픽셀 ≥ 10%)
//   거절    메모리 팩의 어긋난 기술: 블록 크기(BLOCK_SIZE)·텍스처 수(TEXTURE_COUNT)·샘플러 수(SAMPLER_COUNT)·단계(SHADER_STAGE)·
//           compute 줄(COMPUTE)이 그 이유(세부 값)로 실패, 새 종류 이름(data.extra)은 새로 등록되어 빌트인과 다름
//   조리법  오른쪽 머티리얼(표본은 모두 불투명)은 깊이 선행·불투명·그림자 종류만 있고 반투명은 없음(알파 꼴로 패스 고르기). 반투명 패스를
//           모든 알파 꼴에 둔 기술(dt/blendall)로 만든 머티리얼의 조리법이 기술의 상태(블렌드 normal·깊이 GREATER·안 씀, 불투명 EQUAL,
//           그림자 바이어스, 깊이 선행 색 쓰기 0)를 그대로 가짐
//   시간    같은 속성 표로 범용 변환기(DataMaterial)와 Lit 변환기(LitMaterial)의 만들기(build — 값 버퍼·세트·조리법)를 되풀이해 잼
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_mesh_asset.h"
#include "../../src/core/yr_model_asset.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_pipeline_descriptor.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_data_pipeline.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_lit_asset.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"
#include "yr_gputest_mesh_yrpack.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace yr {
    namespace {
        const uint8_t CLEAR[4] = { 10, 20, 30, 255 };
        const float FOV_Y = 0.8f, CAMERA_Z = -6.0f;

        // Lit(TONEMAPPED, SHADOW_MAP, F32)을 흉내 낸 기술. 세트 2 는 lit_material.glsl 과 같은 꼴(vec4 기본색, vec4 방출 — 넷째 칸 빈칸,
        // vec4 금속도·거칠기·법선 배율·빈칸), 패스는 LitMaterial::create(SOLID·BLENDED)와 같은 상태.
        const char* const HEAD =
            "name = lit_data\n"
            "vertex = POSITION:F32x3 NORMAL:F32x3 TEXCOORD0:F32x2 TANGENT:F32x4\n"
            "value = baseColorFactor vec4 1 1 1 1\n"
            "value = metallicFactor float 1\n"
            "value = roughnessFactor float 1\n"
            "value = emissiveFactor vec3 0 0 0\n"
            "value = normalTexture.scale float 1\n"
            "value = alphaMode string OPAQUE\n"
            "value = doubleSided bool 0\n"
            "texture = baseColorTexture srgb rgba\n"
            "texture = normalTexture linear rgb\n"
            "texture = metallicRoughnessTexture linear gb\n"
            "texture = emissiveTexture srgb rgb\n"
            "alpha = OPAQUE BLEND\n"
            "doubleSided = yes\n"
            "block = baseColorFactor vec4\n"
            "block = emissiveFactor vec3\n"
            "block = - float\n"
            "block = metallicFactor float\n"
            "block = roughnessFactor float\n"
            "block = normalTexture.scale float\n"
            "block = - float\n"
            "slot = baseColorTexture white\n"
            "slot = normalTexture normal\n"
            "slot = metallicRoughnessTexture white\n"
            "slot = emissiveTexture white\n"
            "samplers = 1\n";
        const char* const PASSES =
            "pass = lit.depthPrepass vertex=scene/lit.vert fragment=none colorWrite=0 alpha=OPAQUE,MASK\n"
            "pass = lit.opaque vertex=scene/lit.vert fragment=scene/lit_tonemap.frag srgb=scene/lit_tonemap_srgb.frag clusterVertex=scene/lit_cluster.vert"
            " clusterFragment=scene/lit_cluster_tonemap.frag clusterSrgb=scene/lit_cluster_tonemap_srgb.frag depth=EQUAL depthWrite=no alpha=OPAQUE,MASK\n"
            "pass = lit.shadow vertex=scene/lit.vert colorWrite=0 bias=-1,-1.5,0 alpha=OPAQUE,MASK\n"
            "pass = lit.transparent vertex=scene/lit.vert fragment=scene/lit_tonemap.frag srgb=scene/lit_tonemap_srgb.frag clusterVertex=scene/lit_cluster.vert"
            " clusterFragment=scene/lit_cluster_tonemap.frag clusterSrgb=scene/lit_cluster_tonemap_srgb.frag depthWrite=no blend=normal sort=back alpha=BLEND\n";

        std::string without(std::string s, const char* line) {   // 시험 자료 다듬기(마지막 것 하나를 뺌)
            const size_t at = s.rfind(line);
            if (at != std::string::npos) { s.erase(at, std::strlen(line)); }
            return s;
        }

        /// 한 절반: 씬과 불러온 것. 소멸 차례(아래부터): 노드 → 항목 → Transform → 빛 → 씬 → 보기 → 머티리얼·메시.
        struct Half {
            const char* name = nullptr;
            double loadMs = 0;
            AssetRef<ModelAsset> model;
            std::vector<AssetRef<MeshAsset>> meshes;
            std::vector<AssetRef<LitMaterial>> lit;       // 왼쪽
            std::vector<AssetRef<DataMaterial>> data;     // 오른쪽
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam, sunT;
            SceneLight<> sun;
            std::unique_ptr<Transform3D<>[]> nodes;
            std::vector<std::unique_ptr<RenderItem3D<>>> items;
            std::unique_ptr<PassGraph> node;
        };

        class DataMeshBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~DataMeshBlock() override {
                if (target) { target->setRecorder(nullptr); }
                for (Half* h : { &l, &r }) {
                    if (h->node) { h->view.removeTarget(h->node.get()); }
                }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                for (int i = 0; i < 4; ++i) { o.color[0].clear[i] = float(CLEAR[i]) / 255.0f; }
                return o;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (W < 256 || H < 128 || (W & 1u)) { YR_LOG("[datamesh] size must be at least 256x128 with an even width\n"); return false; }
                half = W / 2;
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만(mesh 블록과 같은 팩이면 이미 붙어 있음 — 다시 붙여도 됨)
                static std::vector<uint8_t> memoryPack;
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_mesh_yrpack, yr_gputest_mesh_yrpack_size)) {
                        YR_LOG("[datamesh] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    if (!makeMemoryPack(&memoryPack) || !attachAssetPack(memoryPack.data(), memoryPack.size())) {
                        YR_LOG("[datamesh] attachAssetPack memory (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
                l.name = "lit";
                r.name = "data";
                if (!lit.create(LitOutput::TONEMAPPED, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT)) {
                    YR_LOG("[datamesh] LitPipeline::create (%u)\n", unsigned(Graphics::lastResult()));
                    return false;
                }
                names[0] = { "lit.depthPrepass", lit.depthPrepass() };
                names[1] = { "lit.opaque", lit.opaque() };
                names[2] = { "lit.transparent", lit.transparent() };
                names[3] = { "lit.shadow", lit.shadow() };
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;   // 스레드 없는 웹 빌드: 주문 자리에서 바로(K2)
#else
                const uint32_t threads = 2;
#endif
                // 왼쪽: Lit 변환기(mesh 블록과 같은 길)
                AssetManager la(threads);
                la.addLoader<PipelineDescriptor>();
                la.addLoader<Texture>();
                la.addLoader<MeshAsset>();
                la.addLoader<ModelAsset>();
                {
                    AssetReceipt<PipelineDescriptor> slot;
                    la.order<PipelineDescriptor>("scene/lit", &slot);
                    la.wait(slot.order());
                    if (slot.status() != AssetReceipt<PipelineDescriptor>::Status::RECEIVED) { YR_LOG("[datamesh] scene/lit: detail %u\n", slot.detail()); return false; }
                    litDesc = slot.ref();
                }
                if (!la.addLoader<LitMaterial>(LitMaterialLoading{ &lit, litDesc.get() })) { YR_LOG("[datamesh] addLoader<LitMaterial>\n"); return false; }
                // 오른쪽: 데이터 파이프라인(관리자를 따로 — 같은 경로의 머티리얼을 다른 T 로 만듦)
                AssetManager ra(threads);
                ra.addLoader<ShaderAsset>();
                ra.addLoader<Texture>();
                ra.addLoader<MeshAsset>();
                ra.addLoader<ModelAsset>();
                if (!ra.addLoader<DataPipeline>(DataPipelineLoading{ names, 4 })) { YR_LOG("[datamesh] addLoader<DataPipeline>\n"); return false; }
                if (!rejections(ra)) { return false; }
                {
                    AssetReceipt<DataPipeline> slot;
                    ra.order<DataPipeline>("dt/lit", &slot);
                    ra.wait(slot.order());
                    if (slot.status() != AssetReceipt<DataPipeline>::Status::RECEIVED) {
                        YR_LOG("[datamesh] dt/lit: result %u detail 0x%x (gfx %u reason %u)\n", unsigned(slot.result()), slot.detail(), unsigned(Graphics::lastResult()),
                               unsigned(Graphics::lastReason()));
                        return false;
                    }
                    pipeline = slot.ref();
                }
                if (pipeline->passCount() != 4 || pipeline->findKind("lit.opaque") != lit.opaque() || pipeline->findKind("lit.shadow") != lit.shadow()) {
                    YR_LOG("[datamesh] dt/lit kinds do not point at the builtin Lit kinds\n");
                    return false;
                }
                if (pipeline->descriptor().blockSize() != 48) { YR_LOG("[datamesh] block size %u (want 48)\n", pipeline->descriptor().blockSize()); return false; }
                {
                    AssetReceipt<DataPipeline> slot;
                    ra.order<DataPipeline>("dt/blendall", &slot);
                    ra.wait(slot.order());
                    if (slot.status() != AssetReceipt<DataPipeline>::Status::RECEIVED) { YR_LOG("[datamesh] dt/blendall: detail 0x%x\n", slot.detail()); return false; }
                    blendAll = slot.ref();
                }
                if (!ra.addLoader<DataMaterial>(DataMaterialLoading{ pipeline.get() })) { YR_LOG("[datamesh] addLoader<DataMaterial>\n"); return false; }
                if (!load(la, l) || !load(ra, r) || !expand(l) || !expand(r) || !makeView(l) || !makeView(r)) { return false; }
                if (!timeConverters()) { return false; }
                if (!makeBlit(node)) { return false; }
                node.setRecorder(this);
                node.setPredecessor(0, l.node.get());
                node.setPredecessor(1, r.node.get());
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

            bool check(uint32_t frame, const ReadbackResult& rb) override {
                if (rb.result != GfxResult::OK || rb.width != W || rb.height != H || rb.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[datamesh] frame %u: result %u %ux%u format %u\n", frame, unsigned(rb.result), rb.width, rb.height, unsigned(rb.format));
                    return false;
                }
                const uint8_t* img = static_cast<const uint8_t*>(rb.data);
                uint32_t differ = 0, drawn = 0;
                int worst = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < half; ++x) {
                        const uint8_t* a = img + (size_t(y) * W + x) * 4;
                        const uint8_t* b = a + size_t(half) * 4;
                        int d = 0;
                        for (int k = 0; k < 4; ++k) { d = std::max(d, std::abs(int(a[k]) - int(b[k]))); }
                        worst = std::max(worst, d);
                        differ += d ? 1u : 0u;
                        drawn += (b[0] != CLEAR[0] || b[1] != CLEAR[1] || b[2] != CLEAR[2]) ? 1u : 0u;
                    }
                }
                const uint32_t total = half * H;
                const bool ok = differ == 0 && drawn * 10 >= total;
                YR_LOG("[datamesh] frame %u data vs lit: differ %u of %u, max %d, data drawn %u%s\n", frame, differ, total, worst, drawn, ok ? "" : "  <-- wrong");
                YR_LOG("[datamesh] load: lit %.2f ms, data %.2f ms (data includes no pipeline load); build x%u: lit %.3f ms, data %.3f ms per material\n", l.loadMs,
                       r.loadMs, ROUNDS, litBuildMs, dataBuildMs);
                return ok;
            }

        private:
            static constexpr uint32_t ROUNDS = 50;
            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, half = 0;
            LitPipeline lit;
            DataPassName names[4];
            AssetRef<PipelineDescriptor> litDesc;
            AssetRef<DataPipeline> pipeline, blendAll;
            Half l, r;
            double litBuildMs = 0, dataBuildMs = 0;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;

            /// 기술 글들(PIPELINE_DESC)의 메모리 팩. 묶음 "dt", 항목은 경로 차례.
            static bool makeMemoryPack(std::vector<uint8_t>* pack) {
                static std::string texts[8];
                const std::string head(HEAD), passes(PASSES);
                const char* paths[8] = { "dt/bad_samplers", "dt/bad_size", "dt/bad_slots", "dt/blendall", "dt/compute", "dt/lit", "dt/newkind", "dt/stage" };
                std::string samplers2 = head;
                samplers2.replace(samplers2.find("samplers = 1"), 12, "samplers = 2");
                texts[0] = samplers2 + passes;
                texts[1] = without(head, "block = - float\n") + passes;          // 44 바이트(셰이더는 48)
                texts[2] = without(head, "slot = emissiveTexture white\n") + passes;
                std::string all = passes;
                all.replace(all.rfind("alpha=BLEND"), 11, "alpha=OPAQUE,MASK,BLEND");
                texts[3] = head + all;
                texts[4] = head + passes + "compute = later\n";
                texts[5] = head + passes;
                texts[6] = head + "pass = data.extra vertex=scene/lit.vert colorWrite=0 sort=back\n";
                texts[7] = head + "pass = lit.opaque vertex=scene/lit_tonemap.frag fragment=scene/lit_tonemap.frag\n";
                std::string chars("dt", 3);   // 묶음 이름 "dt" + NUL
                uint32_t pathAt[8];
                for (int i = 0; i < 8; ++i) { pathAt[i] = uint32_t(chars.size()); chars.append(paths[i]); chars.push_back('\0'); }
                const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + 8 * sizeof(PackEntry) + chars.size();
                const size_t dataAt = (tables + 7) & ~size_t(7);
                size_t raw = 0;
                for (const std::string& t : texts) { raw += t.size(); }
                pack->assign(dataAt + raw, 0);
                PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack->size(), 1, 1, 8, uint32_t(chars.size()) };
                PackBundle bu{ 0, 2, 0, 1 };   // 이름 길이 2
                PackRegion rg{ PackCodec::NONE, 0, dataAt, raw, raw };
                size_t at = sizeof(h);
                std::memcpy(pack->data(), &h, sizeof(h));
                std::memcpy(pack->data() + at, &bu, sizeof(bu)); at += sizeof(bu);
                std::memcpy(pack->data() + at, &rg, sizeof(rg)); at += sizeof(rg);
                uint64_t off = 0;
                for (int i = 0; i < 8; ++i) {
                    const size_t n = texts[i].size();
                    const PackEntry e{ AssetType::PIPELINE_DESC, pathAt[i], uint32_t(std::strlen(paths[i])), 0, off, n };
                    std::memcpy(pack->data() + at, &e, sizeof(e)); at += sizeof(e);
                    std::memcpy(pack->data() + dataAt + off, texts[i].data(), n);
                    off += n;
                }
                std::memcpy(pack->data() + at, chars.data(), chars.size());
                return true;
            }

            /// 어긋난 기술은 그 이유로 실패하고, 새 종류 이름은 새로 등록됨.
            bool rejections(AssetManager& ra) {
                struct Want { const char* path; DataPipelineResult result; uint32_t pass; };
                const Want wants[5] = {
                    { "dt/bad_size", DataPipelineResult::BLOCK_SIZE, 0 },
                    { "dt/bad_slots", DataPipelineResult::TEXTURE_COUNT, 0 },
                    { "dt/bad_samplers", DataPipelineResult::SAMPLER_COUNT, 0 },
                    { "dt/stage", DataPipelineResult::SHADER_STAGE, 0 },
                    { "dt/compute", DataPipelineResult::COMPUTE, 0 },
                };
                bool ok = true;
                for (const Want& w : wants) {
                    AssetReceipt<DataPipeline> slot;
                    ra.order<DataPipeline>(w.path, &slot);
                    ra.wait(slot.order());
                    const uint32_t want = (w.pass << 8) | uint32_t(w.result);
                    const bool good = slot.status() != AssetReceipt<DataPipeline>::Status::RECEIVED && slot.detail() == want;
                    YR_LOG("[datamesh] reject %s: status %u result %u detail 0x%x (want 0x%x)%s\n", w.path, unsigned(slot.status()), unsigned(slot.result()), slot.detail(),
                           want, good ? "" : "  <-- wrong");
                    ok = ok && good;
                }
                AssetReceipt<DataPipeline> slot;
                ra.order<DataPipeline>("dt/newkind", &slot);
                ra.wait(slot.order());
                if (slot.status() != AssetReceipt<DataPipeline>::Status::RECEIVED) {
                    YR_LOG("[datamesh] dt/newkind: result %u detail 0x%x  <-- wrong\n", unsigned(slot.result()), slot.detail());
                    return false;
                }
                const ScenePass k = slot.ref()->findKind("data.extra");
                const bool fresh = k.isValid() && k != lit.depthPrepass() && k != lit.opaque() && k != lit.transparent() && k != lit.shadow() &&
                                   k.sortOrder() == ViewSortOrder::BACK_TO_FRONT && slot.ref()->findKind("lit.opaque") == ScenePass();
                YR_LOG("[datamesh] new kind data.extra: index %u sort %u%s\n", k.index(), unsigned(k.sortOrder()), fresh ? "" : "  <-- wrong");
                return ok && fresh;
            }

            /// 모델 → 메시·머티리얼. 시간은 모델 주문부터 마지막 수령까지.
            bool load(AssetManager& assets, Half& h) {
                const auto t0 = std::chrono::steady_clock::now();
                AssetReceipt<ModelAsset> ms;
                assets.order<ModelAsset>("m/f", &ms);
                assets.wait(ms.order());
                if (ms.status() != AssetReceipt<ModelAsset>::Status::RECEIVED) { YR_LOG("[datamesh] %s model: detail %u\n", h.name, ms.detail()); return false; }
                h.model = ms.ref();
                const ModelAsset& m = *h.model;
                const bool isData = &h == &r;
                std::vector<AssetReceipt<MeshAsset>> meshSlots(m.meshCount());
                std::vector<AssetReceipt<LitMaterial>> litSlots(isData ? 0 : m.slotCount());
                std::vector<AssetReceipt<DataMaterial>> dataSlots(isData ? m.slotCount() : 0);
                for (uint32_t i = 0; i < m.meshCount(); ++i) { assets.order<MeshAsset>(m.mesh(i).path.c_str(), &meshSlots[i]); }
                for (uint32_t i = 0; i < m.slotCount(); ++i) {
                    if (isData) { assets.order<DataMaterial>(m.slotPath(i).c_str(), &dataSlots[i]); }
                    else { assets.order<LitMaterial>(m.slotPath(i).c_str(), &litSlots[i]); }
                }
                for (uint32_t i = 0; i < m.meshCount(); ++i) {
                    assets.wait(meshSlots[i].order());
                    if (meshSlots[i].status() != AssetReceipt<MeshAsset>::Status::RECEIVED) { YR_LOG("[datamesh] %s: mesh detail %u\n", h.name, meshSlots[i].detail()); return false; }
                    h.meshes.push_back(meshSlots[i].ref());
                }
                for (uint32_t i = 0; i < m.slotCount(); ++i) {
                    if (isData) {
                        assets.wait(dataSlots[i].order());
                        if (dataSlots[i].status() != AssetReceipt<DataMaterial>::Status::RECEIVED) {
                            YR_LOG("[datamesh] %s: result %u detail %u (gfx %u reason %u)\n", m.slotPath(i).c_str(), unsigned(dataSlots[i].result()), dataSlots[i].detail(),
                                   unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                            return false;
                        }
                        h.data.push_back(dataSlots[i].ref());
                    }
                    else {
                        assets.wait(litSlots[i].order());
                        if (litSlots[i].status() != AssetReceipt<LitMaterial>::Status::RECEIVED) {
                            YR_LOG("[datamesh] %s: result %u detail %u\n", m.slotPath(i).c_str(), unsigned(litSlots[i].result()), litSlots[i].detail());
                            return false;
                        }
                        h.lit.push_back(litSlots[i].ref());
                    }
                }
                h.loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                return true;
            }

            /// 노드 트리 → Transform 계층 + 항목(메시 부분마다 하나, 단계 0).
            bool expand(Half& h) {
                const ModelAsset& m = *h.model;
                h.nodes = std::make_unique<Transform3D<>[]>(m.nodeCount());
                for (uint32_t i = 0; i < m.nodeCount(); ++i) {
                    const ModelNode& n = m.node(i);
                    Transform3D<>& t = h.nodes[i];
                    if (n.parent != MODEL_FILE_NONE && !h.nodes[n.parent].addChild(&t)) { YR_LOG("[datamesh] addChild %u\n", i); return false; }
                    t.setLocalPosition(vec3(n.translation[0], n.translation[1], n.translation[2]));
                    t.setLocalRotation(quat(n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3]));
                    t.setLocalScale(vec3(n.scale[0], n.scale[1], n.scale[2]));
                    if (n.mesh == MODEL_FILE_NONE) { continue; }
                    const ModelMesh& mm = m.mesh(n.mesh);
                    const MeshAsset& mesh = *h.meshes[n.mesh];
                    for (uint32_t p = 0; p < mesh.partCount(); ++p) {
                        const MeshPart& part = mesh.part(0, p);
                        auto item = std::make_unique<RenderItem3D<>>();
                        SceneGeometry g;
                        g.mesh = mesh.mesh();
                        g.first = part.first;
                        g.count = part.count;
                        g.vertexLayout = mesh.vertexLayout();
                        item->setGeometry(g);
                        const uint32_t slot = mm.firstSlot + part.materialSlot;
                        item->setMaterial(h.data.empty() ? static_cast<Material*>(h.lit[slot].get()) : static_cast<Material*>(h.data[slot].get()));
                        item->setLocalAABB(AABB3D(vec4(part.bounds.aabbMin[0], part.bounds.aabbMin[1], part.bounds.aabbMin[2], 0),
                                                  vec4(part.bounds.aabbMax[0], part.bounds.aabbMax[1], part.bounds.aabbMax[2], 0)));
                        item->setMotion(SceneMotion::STATIC);
                        item->source.attachTo(&t);
                        h.scene.add(item.get());
                        h.items.push_back(std::move(item));
                    }
                }
                return true;
            }

            bool makeView(Half& h) {
                h.cam.setLocalPosition(vec3(0, 0, CAMERA_Z));
                h.view.addScene(&h.scene);
                h.view.camera.attachTo(&h.cam);
                h.view.setPerspective(FOV_Y, 0.1f, 50.0f);
                h.scene.setAmbient(vec3(0.25f, 0.25f, 0.27f), vec3(0.1f, 0.1f, 0.1f));
                vec3 d(0.3f, -0.4f, 1.0f);
                d = d / d.length();
                const vec3 z(0, 0, 1);
                const vec3 axis(z.y * d.z - z.z * d.y, z.z * d.x - z.x * d.z, z.x * d.y - z.y * d.x);
                h.sunT.setLocalRotation(quat::rotation(axis / axis.length(), std::atan2(axis.length(), z.dot(d))));
                h.sun.setType(LightType::DIRECTIONAL);
                h.sun.setIntensity(1.5f);
                h.sun.setColor(vec3(1, 1, 1));
                h.sun.source.attachTo(&h.sunT);
                h.scene.addLight(&h.sun);
                RenderPassCreationOptions o;
                o.width = half;
                o.height = H;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.color[0].sampledAfter = true;
                for (int i = 0; i < 4; ++i) { o.color[0].clear[i] = float(CLEAR[i]) / 255.0f; }
                o.depth.format = TextureFormat::D32_FLOAT;
                RenderPass rp = Graphics::createRenderPass(o);
                if (!rp) { YR_LOG("[datamesh] half pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                h.node = std::make_unique<PassGraph>(rp);
                // 오른쪽도 빌트인 종류(기술의 pass 줄이 가리킴)라 같은 목록
                if (!h.view.addTarget(h.node.get(), 0, lit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[datamesh] %s addTarget\n", h.name); return false; }
                return true;
            }

            /// 같은 속성 표들로 두 변환기의 build 를 ROUNDS 번씩(텍스처는 대체·흰색 — 둘 다 같음). 머티리얼 하나당 평균.
            bool timeConverters() {
                const ModelAsset& m = *l.model;
                std::vector<LitMaterialStaged> ls(m.slotCount());
                std::vector<DataMaterialStaged> ds(m.slotCount());
                const LitMaterialLoading lctx{ &lit, litDesc.get() };
                const DataMaterialLoading dctx{ pipeline.get() };
                for (uint32_t i = 0; i < m.slotCount(); ++i) {
                    std::vector<uint8_t> bytes = readAsset(AssetType::MATERIAL, m.slotPath(i).c_str());
                    uint32_t detail = 0;
                    std::vector<uint8_t> copy = bytes;
                    if (!AssetLoader<LitMaterial>::decode(lctx, std::move(copy), &ls[i], &detail) || !AssetLoader<DataMaterial>::decode(dctx, std::move(bytes), &ds[i], &detail)) {
                        YR_LOG("[datamesh] decode %s: detail %u\n", m.slotPath(i).c_str(), detail);
                        return false;
                    }
                }
                const Texture* noTextures[8] = {};
                bool ok = true;
                auto t0 = std::chrono::steady_clock::now();
                for (uint32_t k = 0; k < ROUNDS; ++k) {
                    for (uint32_t i = 0; i < m.slotCount(); ++i) {
                        auto out = std::make_unique<LitMaterial>();
                        uint32_t detail = 0;
                        ok = AssetLoader<LitMaterial>::build(lctx, ls[i], noTextures, out.get(), &detail) && ok;
                    }
                }
                auto t1 = std::chrono::steady_clock::now();
                for (uint32_t k = 0; k < ROUNDS; ++k) {
                    for (uint32_t i = 0; i < m.slotCount(); ++i) {
                        auto out = std::make_unique<DataMaterial>();
                        uint32_t detail = 0;
                        ok = AssetLoader<DataMaterial>::build(dctx, ds[i], noTextures, out.get(), &detail) && ok;
                    }
                }
                auto t2 = std::chrono::steady_clock::now();
                const double n = double(ROUNDS) * double(m.slotCount());
                litBuildMs = std::chrono::duration<double, std::milli>(t1 - t0).count() / n;
                dataBuildMs = std::chrono::duration<double, std::milli>(t2 - t1).count() / n;
                if (!ok) { YR_LOG("[datamesh] converter build failed while timing\n"); return false; }
                return recipes(ds);
            }

            /// 알파 꼴로 패스 고르기와 패스 상태가 조리법에 그대로 들어감(머리말 "조리법").
            bool recipes(const std::vector<DataMaterialStaged>& ds) {
                bool ok = true;
                for (size_t i = 0; i < r.data.size(); ++i) {
                    const DataMaterial& m = *r.data[i];
                    const bool good = m.hasPass(lit.depthPrepass()) && m.hasPass(lit.opaque()) && m.hasPass(lit.shadow()) && !m.hasPass(lit.transparent());
                    if (!good) { YR_LOG("[datamesh] material %u: kinds by alpha mode  <-- wrong\n", unsigned(i)); }
                    ok = ok && good;
                }
                DataMaterial all;
                uint32_t detail = 0;
                const Texture* noTextures[8] = {};
                if (ds.empty() || !AssetLoader<DataMaterial>::build(DataMaterialLoading{ blendAll.get() }, ds[0], noTextures, &all, &detail)) {
                    YR_LOG("[datamesh] blendall build: detail %u  <-- wrong\n", detail);
                    return false;
                }
                const PipelineCreationOptions* tr = all.passOptions(lit.transparent());
                const PipelineCreationOptions* op = all.passOptions(lit.opaque());
                const PipelineCreationOptions* sh = all.passOptions(lit.shadow());
                const PipelineCreationOptions* pre = all.passOptions(lit.depthPrepass());
                const bool good = tr && op && sh && pre && tr->alphaBlend[0] == AlphaBlend::normal() && tr->depthStencil.depthTest &&
                                  tr->depthStencil.comparison == CompareOp::GREATER && !tr->depthStencil.depthWrite && tr->fragmentShader &&
                                  op->alphaBlend[0] == AlphaBlend::overwrite() && op->depthStencil.comparison == CompareOp::EQUAL && !op->depthStencil.depthWrite &&
                                  sh->depthStencil.depthBiasConstant == -1.0f && sh->depthStencil.depthBiasSlope == -1.5f && !sh->fragmentShader &&
                                  pre->colorWriteMask[0] == 0 && pre->depthStencil.depthWrite && op->colorWriteMask[0] == COLOR_WRITE_ALL &&
                                  op->vertexStride == 48 && op->vertexAttributeCount == 4 && all.hasLightClusterShaders(lit.opaque()) == Graphics::supports(GfxFeature::STORAGE_BUFFER);
                YR_LOG("[datamesh] recipes (blendall: transparent blend normal, opaque EQUAL, shadow bias, prepass no color)%s\n", good ? "" : "  <-- wrong");
                return ok && good;
            }

            bool makeBlit(PassGraph& node) {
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
                const Texture results[2] = { l.node->getPass().colorTarget(0), r.node->getPass().colorTarget(0) };
                const Texture* list[2] = { &results[0], &results[1] };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[datamesh] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                return true;
            }
        };
    }

    GpuTestBlock* createDataMeshBlock() { return new DataMeshBlock; }
}
