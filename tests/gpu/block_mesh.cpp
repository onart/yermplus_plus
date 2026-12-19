// mesh 블록(spec-07b K6c Q9): glTF 표본(tests/gpu/models/mesh_sample.gltf)을 yr_gltf 로 두 번 구워(F32 lit 기술·양자화 lit_quantized 기술)
// 팩(EMBED)에 넣고, 애셋 관리자로 모델(ModelAsset) → 메시(MeshAsset)·머티리얼(AssetLoader<LitMaterial> — 속성 표 + 텍스처 → LitMaterial)을
// 불러 노드 트리를 씬에 펼쳐(윗단의 예) 빌트인 Lit(TONEMAPPED, forward)으로 그립니다. 왼쪽 절반 = F32 판, 오른쪽 절반 = 양자화 판.
// 검사(두 절반 각각):
//   방향   판(board)의 네 칸이 그림의 왼쪽 위 빨강·오른쪽 위 초록·왼쪽 아래 파랑·오른쪽 아래 흰색(uv 방향·좌우 뒤집힘 없음)
//          뒤판(plate, 앞에서 보면 뒷면)이 버려져 판 가장자리 밖은 지운 색(감김·앞면), 오른쪽 (1.75, 0) 도 지운 색
//          부모 노드(Z +90° 회전·배율 2) 밑 표식: 빨강이 위 (0, 1.6), 초록이 왼쪽 (−1.6, 0)(쿼터니언 Z 뒤집기·TRS 곱 차례)
//          양면 판(뒷면이 보임)이 자홍(setDoubleSided), 구가 그려짐
//   양자화 두 절반의 픽셀 차(성분 차 > 2 인 픽셀 ≤ 0.5%, 최대 ≤ 12)
//   꼴     구운 메시의 정점 꼴(MeshAsset::vertexLayout)이 그 판 기술의 정점 꼴(PipelineDescriptor::vertexLayout)과 같음(도구와 런타임 파서가
//          같은 오프셋을 셈), 항목에 vertexLayout 을 주어 디버그 대조(SceneGeometry::vertexLayout)도 탐
// 로드 시간(모델·메시·머티리얼·텍스처, 관리자 주문 → 다 받음)을 판마다 적습니다.
// mesh_flat·mesh_expand(spec-12 J3): 손으로 펼치는 대신 판마다 장 파일(tests/gpu/stages/mesh_<f|q>_<flat|expand>.yrstage, 모델 칸 하나)을
// 놓아 같은 씬을 만듭니다. 검사는 같고, 이미지는 mesh 와 차 0 이어야 합니다(gputest 결과를 yr_imgcmp 로 mesh 와 대조).
// mesh_gltf(spec-54 GL3): 굽지 않은 원본(gputest_gltfsrc 팩의 mesh_sample.gltf + PNG)을 런타임 가져오기(GltfImporter — F32 판은 엔진에 심은
// lit, 양자화 판은 팩의 lit_quantized 기술)로 받아 GltfImportResult::spawn(StageSceneContext::spawnModel)으로 펼칩니다. 검사는 같습니다.
// 텍스처가 도구의 UASTC KTX2 가 아니라 RGBA8 + 밉 생성이라 그림은 mesh 와 조금 다릅니다(바이트 대조 없음).
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_mesh_asset.h"
#include "../../src/core/yr_model_asset.h"
#include "../../src/core/yr_pipeline_descriptor.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_lit_asset.h"
#include "../../src/scene/yr_stage_scene.h"
#if defined(YR_GLTF_IMPORT)
#include "../../src/scene/yr_gltf_importer.h"
#include "yr_gputest_gltfsrc_yrpack.h"
#endif
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"
#include "yr_gputest_mesh_yrpack.h"
#include "yr_gputest_stages_yrpack.h"
#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"

namespace yr {
    namespace {
        const uint8_t CLEAR[4] = { 10, 20, 30, 255 };
        const float FOV_Y = 0.8f, CAMERA_Z = -6.0f;

        /// 한 판(F32·양자화)의 씬과 불러온 것. 소멸 차례(아래부터): 노드 → 항목 → Transform → 빛 → 씬 → 보기 → 머티리얼·메시.
        struct Half {
            const char* prefix = nullptr;
            double loadMs = 0;
            LitPipeline lit;
            AssetRef<PipelineDescriptor> descriptor;
            AssetRef<ModelAsset> model;
            Array<AssetRef<MeshAsset>> meshes;
            Array<AssetRef<LitMaterial>> materials;   // 칸 차례
            View3D view;
            Scene3D<> scene;
            Transform3D<> cam, sunT;
            SceneLight<> sun;
            UniquePtr<Transform3D<>[]> nodes;
            Array<UniquePtr<RenderItem3D<>>> items;
            // 장 판(mesh_flat·mesh_expand): 장 → 맥락 → 등록표 차례로 사라짐(놓인 부품은 수거 때 풀 칸·애셋 참조를 놓음)
            StageRegistry registry;
            UniquePtr<StageSceneContext> stageContext;
            Stage stage;
#if defined(YR_GLTF_IMPORT)
            // 런타임 가져오기 판(mesh_gltf): 결과(애셋 참조)와 펼친 엔티티(블록 소멸 때 destroy)
            GltfImportResult imported;
            Array<Entity> spawned;
#endif
            UniquePtr<PassGraph> node;
        };

        /// 씬을 만드는 길: 손으로 펼침(mesh), 장 FLAT(mesh_flat), 장 EXPAND(mesh_expand), 런타임 가져오기 + spawnModel(mesh_gltf).
        enum class MeshPlacement : uint8_t { HAND, FLAT, EXPAND, GLTF };

#if defined(YR_GLTF_IMPORT)
        /// mesh_gltf 의 바깥 파일 읽기(작업 스레드): 원본 팩 g/<이름>.
        bool readGltfSource(void*, StringView path, Array<uint8_t>* out) {
            *out = readAsset(AssetType::BLOB, ("g/" + String(path)).cStr());
            return !out->empty();
        }
#endif

        class MeshBlock final : public GpuTestBlock, public PassRecorder {
        public:
            explicit MeshBlock(MeshPlacement p) : placement(p) {}
            ~MeshBlock() override {
                if (target) { target->setRecorder(nullptr); }
                for (Half* h : { &f, &q }) {
                    if (h->node) { h->view.removeTarget(h->node.get()); }
                    h->stage.unload();
#if defined(YR_GLTF_IMPORT)
                    for (Entity& e : h->spawned) { e.destroy(); }
#endif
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
                if (W < 256 || H < 128 || (W & 1u)) { YR_LOG("[mesh] size must be at least 256x128 with an even width\n"); return false; }
                half = W / 2;
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_mesh_yrpack, yr_gputest_mesh_yrpack_size)) {
                        YR_LOG("[mesh] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
                static bool stagesAttached = false;
                if ((placement == MeshPlacement::FLAT || placement == MeshPlacement::EXPAND) && !stagesAttached) {
                    if (!attachAssetPack(yr_gputest_stages_yrpack, yr_gputest_stages_yrpack_size)) {
                        YR_LOG("[mesh] attachAssetPack stages (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    stagesAttached = true;
                }
                f.prefix = "m/f";
                q.prefix = "m/q";
                if (!f.lit.create(LitOutput::TONEMAPPED, LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT) ||
                    !q.lit.create(LitOutput::TONEMAPPED, LitShadowMode::SHADOW_MAP, LitVertexFormat::QUANTIZED)) {
                    YR_LOG("[mesh] LitPipeline::create (%u)\n", unsigned(Graphics::lastResult()));
                    return false;
                }
                if (q.lit.getVertexFormat() != LitVertexFormat::QUANTIZED || q.lit.create(LitOutput::TONEMAPPED, LitShadowMode::SHADOW_MAP, LitVertexFormat::QUANTIZED) == false) {
                    YR_LOG("[mesh] vertex format getter or re-create with the same format\n");
                    return false;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                AssetManager assets(0);   // 스레드 없는 웹 빌드: 주문 자리에서 바로(K2)
#else
                AssetManager assets(2);
#endif
                assets.addLoader<PipelineDescriptor>();
                assets.addLoader<Texture>();
                assets.addLoader<MeshAsset>();
                assets.addLoader<ModelAsset>();
                assets.addLoader<StageRecord>();
                const char* const descPaths[2] = { "scene/lit", "scene/lit_quantized" };
                Half* const halves[2] = { &f, &q };
                for (int i = 0; i < 2; ++i) {
                    AssetReceipt<PipelineDescriptor> slot;
                    assets.order<PipelineDescriptor>(descPaths[i], &slot);
                    assets.wait(slot.order());
                    if (slot.status() != AssetReceipt<PipelineDescriptor>::Status::RECEIVED) {
                        YR_LOG("[mesh] %s: result %u detail %u\n", descPaths[i], unsigned(slot.result()), slot.detail());
                        return false;
                    }
                    halves[i]->descriptor = slot.ref();
                }
                for (Half* h : halves) {
                    // 변환기는 판마다 다른 문맥(파이프라인 + 기술)으로 다시 등록합니다(그 뒤 주문부터 새 문맥).
                    if (!assets.addLoader<LitMaterial>(LitMaterialLoading{ &h->lit, h->descriptor.get() })) { YR_LOG("[mesh] %s: addLoader<LitMaterial>\n", h->prefix); return false; }
#if defined(YR_GLTF_IMPORT)
                    if (placement == MeshPlacement::GLTF) {
                        if (!importGltf(*h) || !makeView(*h)) { return false; }
                        continue;
                    }
#endif
                    if (!load(assets, *h) || !(placement == MeshPlacement::HAND ? expand(*h) : place(assets, *h)) || !makeView(*h)) { return false; }
                }
                if (!makeBlit(node)) { return false; }
                node.setRecorder(this);
                node.setPredecessor(0, f.node.get());
                node.setPredecessor(1, q.node.get());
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
                if (r.result != GfxResult::OK || r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[mesh] frame %u: result %u %ux%u format %u\n", frame, unsigned(r.result), r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* img = static_cast<const uint8_t*>(r.data);
                bool ok = true;
                // glTF 좌표의 점 → 절반 안 픽셀(엔진 좌표 = (x, y, −z), 카메라 (0, 0, CAMERA_Z) 가 +Z 를 봄)
                const float t = std::tan(FOV_Y * 0.5f), aspect = float(half) / float(H);
                auto pixel = [&](float gx, float gy, float gz, uint32_t* px, uint32_t* py) {
                    const float vz = -gz - CAMERA_Z;
                    const float nx = gx / (vz * t * aspect), ny = gy / (vz * t);
                    *px = uint32_t(std::lround((nx + 1.0f) * 0.5f * float(half) - 0.5f));
                    *py = uint32_t(std::lround((1.0f - ny) * 0.5f * float(H) - 0.5f));
                };
                auto sample = [&](uint32_t x0, uint32_t px, uint32_t py, int* c) {   // 3×3 평균
                    int s[3] = { 0, 0, 0 };
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            const uint8_t* p = img + (size_t(py + dy) * W + x0 + px + dx) * 4;
                            for (int k = 0; k < 3; ++k) { s[k] += p[k]; }
                        }
                    }
                    for (int k = 0; k < 3; ++k) { c[k] = s[k] / 9; }
                };
                enum Want { RED, GREEN, BLUE, WHITE, MAGENTA, CLEARED, DRAWN };
                struct Probe { const char* what; float x, y, z; Want want; };
                const Probe probes[] = {
                    { "board top-left", -0.5f, 0.5f, 0.0f, RED },
                    { "board top-right", 0.5f, 0.5f, 0.0f, GREEN },
                    { "board bottom-left", -0.5f, -0.5f, 0.0f, BLUE },
                    { "board bottom-right", 0.5f, -0.5f, 0.0f, WHITE },
                    { "plate margin (culled back face)", 1.3f, 1.3f, -0.5f, CLEARED },
                    { "right of board (nothing)", 1.75f, 0.0f, 0.0f, CLEARED },
                    { "marker up (red, parent rotation)", 0.0f, 1.6f, 0.0f, RED },
                    { "marker left (green)", -1.6f, 0.0f, 0.0f, GREEN },
                    { "double-sided back face", 0.0f, -1.6f, 0.0f, MAGENTA },
                    { "sphere", -1.6f, -1.6f, 0.5f, DRAWN },
                };
                for (int side = 0; side < 2; ++side) {
                    const uint32_t x0 = side ? half : 0;
                    for (const Probe& p : probes) {
                        uint32_t px, py;
                        pixel(p.x, p.y, p.z, &px, &py);
                        if (px < 1 || py < 1 || px + 1 >= half || py + 1 >= H) { YR_LOG("[mesh] probe %s off screen\n", p.what); ok = false; continue; }
                        int c[3];
                        sample(x0, px, py, c);
                        const int mx = yr::max(c[0], yr::max(c[1], c[2])), mn = yr::min(c[0], yr::min(c[1], c[2]));
                        bool good = false;
                        switch (p.want) {
                        case RED: good = c[0] > 120 && c[0] > c[1] + 60 && c[0] > c[2] + 60; break;
                        case GREEN: good = c[1] > 120 && c[1] > c[0] + 60 && c[1] > c[2] + 60; break;
                        case BLUE: good = c[2] > 120 && c[2] > c[0] + 60 && c[2] > c[1] + 40; break;
                        case WHITE: good = mn > 100 && mx - mn < 50; break;
                        case MAGENTA: good = c[0] > 120 && c[2] > 120 && c[1] + 60 < yr::min(c[0], c[2]); break;
                        case CLEARED: good = std::abs(c[0] - CLEAR[0]) <= 2 && std::abs(c[1] - CLEAR[1]) <= 2 && std::abs(c[2] - CLEAR[2]) <= 2; break;
                        case DRAWN: good = std::abs(c[0] - CLEAR[0]) + std::abs(c[1] - CLEAR[1]) + std::abs(c[2] - CLEAR[2]) > 30; break;
                        }
                        YR_LOG("[mesh] frame %u %s %s at (%u,%u): %d %d %d%s\n", frame, side ? "quantized" : "float", p.what, px, py, c[0], c[1], c[2], good ? "" : "  <-- wrong");
                        ok = ok && good;
                    }
                }
                // 두 절반의 차
                uint32_t over = 0;
                int worst = 0;
                double sum = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < half; ++x) {
                        const uint8_t* a = img + (size_t(y) * W + x) * 4;
                        const uint8_t* b = a + size_t(half) * 4;
                        int d = 0;
                        for (int k = 0; k < 3; ++k) { d = yr::max(d, std::abs(int(a[k]) - int(b[k]))); sum += std::abs(int(a[k]) - int(b[k])); }
                        worst = yr::max(worst, d);
                        over += d > 2 ? 1u : 0u;
                    }
                }
                const uint32_t total = half * H;
                const bool diffOk = over <= total / 200 && worst <= 12;
                YR_LOG("[mesh] frame %u quantized vs float: pixels over 2 %u of %u (allow %u), max %d, mean %.4f%s\n", frame, over, total, total / 200, worst,
                       sum / (double(total) * 3), diffOk ? "" : "  <-- over");
                YR_LOG("[mesh] load: float %.2f ms, quantized %.2f ms\n", f.loadMs, q.loadMs);
                return ok && diffOk;
            }

        private:
            MeshPlacement placement;
            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, half = 0;
            Half f, q;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;

            /// 모델 → 메시·머티리얼(관리자 주문 → 기다림). 시간은 모델 주문부터 마지막 수령까지.
            bool load(AssetManager& assets, Half& h) {
                const auto t0 = TimePoint::now();
                AssetReceipt<ModelAsset> ms;
                assets.order<ModelAsset>(h.prefix, &ms);
                assets.wait(ms.order());
                if (ms.status() != AssetReceipt<ModelAsset>::Status::RECEIVED) {
                    YR_LOG("[mesh] %s model: result %u detail %u\n", h.prefix, unsigned(ms.result()), ms.detail());
                    return false;
                }
                h.model = ms.ref();
                const ModelAsset& m = *h.model;
                Array<AssetReceipt<MeshAsset>> meshSlots(m.meshCount());
                Array<AssetReceipt<LitMaterial>> matSlots(m.slotCount());
                for (uint32_t i = 0; i < m.meshCount(); ++i) { assets.order<MeshAsset>(m.mesh(i).path.cStr(), &meshSlots[i]); }
                for (uint32_t i = 0; i < m.slotCount(); ++i) { assets.order<LitMaterial>(m.slotPath(i).cStr(), &matSlots[i]); }
                for (uint32_t i = 0; i < m.meshCount(); ++i) {
                    assets.wait(meshSlots[i].order());
                    if (meshSlots[i].status() != AssetReceipt<MeshAsset>::Status::RECEIVED) {
                        YR_LOG("[mesh] %s: result %u detail %u\n", m.mesh(i).path.cStr(), unsigned(meshSlots[i].result()), meshSlots[i].detail());
                        return false;
                    }
                    h.meshes.pushBack(meshSlots[i].ref());
                }
                for (uint32_t i = 0; i < m.slotCount(); ++i) {
                    assets.wait(matSlots[i].order());
                    if (matSlots[i].status() != AssetReceipt<LitMaterial>::Status::RECEIVED) {
                        YR_LOG("[mesh] %s: result %u detail %u (gfx %u reason %u)\n", m.slotPath(i).cStr(), unsigned(matSlots[i].result()), matSlots[i].detail(),
                               unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                        return false;
                    }
                    h.materials.pushBack(matSlots[i].ref());
                }
                h.loadMs = ((TimePoint::now() - t0).seconds() * 1e3);
                // 도구가 구운 꼴 = 런타임 파서가 센 기술의 꼴
                for (uint32_t i = 0; i < m.meshCount(); ++i) {
                    if (h.meshes[i]->vertexLayout() != h.descriptor->vertexLayout()) {
                        YR_LOG("[mesh] %s: vertex layout (stride %u) differs from descriptor %s (stride %u)\n", m.mesh(i).path.cStr(),
                               unsigned(h.meshes[i]->vertexLayout().stride), h.descriptor->name().cStr(), unsigned(h.descriptor->vertexLayout().stride));
                        return false;
                    }
                }
                YR_LOG("[mesh] %s: %u nodes, %u meshes, %u materials, stride %u, %.2f ms\n", h.prefix, m.nodeCount(), m.meshCount(), m.slotCount(),
                       unsigned(h.descriptor->vertexLayout().stride), h.loadMs);
                return true;
            }

            /// 노드 트리 → Transform 계층 + 항목(메시 부분마다 하나, 단계 0).
            bool expand(Half& h) {
                const ModelAsset& m = *h.model;
                h.nodes = makeUnique<Transform3D<>[]>(m.nodeCount());
                for (uint32_t i = 0; i < m.nodeCount(); ++i) {
                    const ModelNode& n = m.node(i);
                    Transform3D<>& t = h.nodes[i];
                    if (n.parent != MODEL_FILE_NONE && !h.nodes[n.parent].addChild(&t)) { YR_LOG("[mesh] addChild %u\n", i); return false; }
                    t.setLocalPosition(vec3(n.translation[0], n.translation[1], n.translation[2]));
                    t.setLocalRotation(quat(n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3]));
                    t.setLocalScale(vec3(n.scale[0], n.scale[1], n.scale[2]));
                    if (n.mesh == MODEL_FILE_NONE) { continue; }
                    const ModelMesh& mm = m.mesh(n.mesh);
                    const MeshAsset& mesh = *h.meshes[n.mesh];
                    for (uint32_t p = 0; p < mesh.partCount(); ++p) {
                        const MeshPart& part = mesh.part(0, p);
                        auto item = makeUnique<RenderItem3D<>>();
                        SceneGeometry g;
                        g.mesh = mesh.mesh();
                        g.first = part.first;
                        g.count = part.count;
                        g.vertexLayout = mesh.vertexLayout();
                        item->setGeometry(g);
                        item->setMaterial(h.materials[mm.firstSlot + part.materialSlot].get());
                        item->setLocalAABB(AABB3D(vec4(part.bounds.aabbMin[0], part.bounds.aabbMin[1], part.bounds.aabbMin[2], 0),
                                                  vec4(part.bounds.aabbMax[0], part.bounds.aabbMax[1], part.bounds.aabbMax[2], 0)));
                        item->setMotion(SceneMotion::STATIC);
                        item->source.attachTo(&t);
                        h.scene.add(item.get());
                        h.items.pushBack(std::move(item));
                    }
                }
                return true;
            }

            /// 장 파일로 놓기(손 펼침과 같은 노드 순·부분 순으로 항목을 등록). 머티리얼은 판의 LitMaterial 변환기(방금 등록한 문맥).
            bool place(AssetManager& assets, Half& h) {
                h.stageContext = makeUnique<StageSceneContext>(&h.scene);
                if (!h.stageContext->registerParts<LitMaterial>(h.registry)) { YR_LOG("[mesh] %s registerParts\n", h.prefix); return false; }
                const bool flat = placement == MeshPlacement::FLAT;
                const char* path = h.prefix[2] == 'f' ? (flat ? "stages/mesh_f_flat.yrstage" : "stages/mesh_f_expand.yrstage")
                                                      : (flat ? "stages/mesh_q_flat.yrstage" : "stages/mesh_q_expand.yrstage");
                if (!h.stage.loadSync(assets, path, h.registry) || h.stage.failures() != 0) {
                    YR_LOG("[mesh] %s stage state %u failures %u reason %u result %u detail %u\n", path, unsigned(h.stage.state()), h.stage.failures(),
                           unsigned(h.stage.lastReason()), unsigned(h.stage.loadResult()), h.stage.loadDetail());
                    return false;
                }
                const StageSceneContext::Stats ss = h.stageContext->stats();
                YR_LOG("[mesh] %s: stage nodes %u (expanded %u), pool items %u registered %u, transforms %u\n", path, unsigned(h.stage.nodeCount()),
                       h.stage.stats().expanded, ss.items, ss.itemsRegistered, ss.transforms);
                const uint32_t nodes = h.model->nodeCount();
                if (h.stage.stats().expanded != (flat ? 0u : nodes) || ss.itemsRegistered == 0 || ss.items != ss.itemsRegistered ||
                    ss.transforms != nodes) {
                    YR_LOG("[mesh] %s: unexpected stage shape (model nodes %u)\n", path, nodes);
                    return false;
                }
                return true;
            }

#if defined(YR_GLTF_IMPORT)
            /// 원본 glTF 를 런타임으로 가져와(F32 판은 심은 lit, 양자화 판은 팩의 기술) 펼칩니다. 시간은 가져오기 + 펼치기.
            bool importGltf(Half& h) {
                static bool srcAttached = false;
                if (!srcAttached) {
                    if (!attachAssetPack(yr_gputest_gltfsrc_yrpack, yr_gputest_gltfsrc_yrpack_size)) {
                        YR_LOG("[mesh] attachAssetPack gltfsrc (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    srcAttached = true;
                }
                const bool quantized = h.prefix[2] == 'q';
                const auto t0 = TimePoint::now();
                GltfImporter importer(1);
                GltfImportOptions o;
                o.path = quantized ? "rt/q" : "rt/f";
                o.descriptor = quantized ? h.descriptor.get() : nullptr;
                o.lit = &h.lit;
                o.read = readGltfSource;
                bool fired = false;
                const GltfImportOrder id = importer.importGltf(readAsset(AssetType::BLOB, "g/mesh_sample.gltf"), o, [&](GltfImportResult&& r) {
                    h.imported = std::move(r);
                    fired = true;
                });
                if (id == 0 || !importer.wait(id) || !fired || !h.imported.ok()) {
                    YR_LOG("[mesh] %s import: status %u detail %u %s\n", h.prefix, unsigned(h.imported.status), h.imported.detail, h.imported.error.cStr());
                    return false;
                }
                for (const String& w : h.imported.warnings) { YR_LOG("[mesh] %s import warning: %s\n", h.prefix, w.cStr()); }
                h.model = h.imported.model;
                h.stageContext = makeUnique<StageSceneContext>(&h.scene);
                if (!h.imported.spawn(*h.stageContext, ModelSpawnOptions(), &h.spawned)) { YR_LOG("[mesh] %s spawn\n", h.prefix); return false; }
                h.loadMs = ((TimePoint::now() - t0).seconds() * 1e3);
                const ModelAsset& m = *h.model;
                // 런타임이 구운 꼴 = 팩의 기술(심은 lit 판도 팩의 lit.yrpipe 와 같아야 함)
                for (const GltfImportedMesh& gm : h.imported.meshes) {
                    if (gm.mesh->vertexLayout() != h.descriptor->vertexLayout()) {
                        YR_LOG("[mesh] %s: vertex layout (stride %u) differs from descriptor %s\n", gm.path.cStr(), unsigned(gm.mesh->vertexLayout().stride),
                               h.descriptor->name().cStr());
                        return false;
                    }
                }
                const StageSceneContext::Stats ss = h.stageContext->stats();
                if (h.spawned.size() != m.nodeCount() || ss.transforms != m.nodeCount() || ss.itemsRegistered == 0 || ss.items != ss.itemsRegistered) {
                    YR_LOG("[mesh] %s: unexpected spawn (entities %u, transforms %u, items %u registered %u, model nodes %u)\n", h.prefix,
                           unsigned(h.spawned.size()), ss.transforms, ss.items, ss.itemsRegistered, m.nodeCount());
                    return false;
                }
                YR_LOG("[mesh] %s runtime: %u nodes, %u meshes, %u materials, %u textures, items %u, %.2f ms\n", h.prefix, m.nodeCount(), m.meshCount(),
                       m.slotCount(), unsigned(h.imported.textures.size()), ss.items, h.loadMs);
                return true;
            }
#endif

            bool makeView(Half& h) {
                h.cam.setLocalPosition(vec3(0, 0, CAMERA_Z));
                h.view.addScene(&h.scene);
                h.view.camera.attachTo(&h.cam);
                h.view.setPerspective(FOV_Y, 0.1f, 50.0f);
                h.scene.setAmbient(vec3(0.25f, 0.25f, 0.27f), vec3(0.1f, 0.1f, 0.1f));
                vec3 d(0.3f, -0.4f, 1.0f);   // 빛이 가는 쪽(+Z 쪽 — 앞면을 비춤)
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
                if (!rp) { YR_LOG("[mesh] half pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                h.node = makeUnique<PassGraph>(rp);
                if (!h.view.addTarget(h.node.get(), 0, h.lit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[mesh] %s addTarget\n", h.prefix); return false; }
                return true;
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
                const Texture results[2] = { f.node->getPass().colorTarget(0), q.node->getPass().colorTarget(0) };
                const Texture* list[2] = { &results[0], &results[1] };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[mesh] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                return true;
            }
        };
    }

    GpuTestBlock* createMeshBlock() { return new MeshBlock(MeshPlacement::HAND); }
    GpuTestBlock* createMeshFlatBlock() { return new MeshBlock(MeshPlacement::FLAT); }
    GpuTestBlock* createMeshExpandBlock() { return new MeshBlock(MeshPlacement::EXPAND); }
#if defined(YR_GLTF_IMPORT)
    GpuTestBlock* createMeshGltfBlock() { return new MeshBlock(MeshPlacement::GLTF); }
#endif
}
