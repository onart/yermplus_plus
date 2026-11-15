// stage 블록(spec-12 J2): 같은 장면(바닥 + 상자 둘 + 방향광·점광 + 카메라, forward Lit TONEMAPPED)을 왼쪽은 코드로 손으로 놓고, 오른쪽은
// 장 파일(StageSceneContext 의 빌트인 부품, 기본 도형 yr:plane·yr:box, 머티리얼 애셋)로 놓아 두 절반이 바이트까지 같은지(차 0) 봅니다.
// 장 파일과 머티리얼 애셋은 블록 안의 메모리 팩이라(EMBED) 모든 백엔드·android 에서 같은 길입니다. 머티리얼 애셋은 블록의 작은 로더가
// "r g b a 금속 거칠기 방출r 방출g 방출b" 글자를 LitMaterial 로 만듭니다(속성 표 .yrmat 굽기 없이).
// 상자 하나는 Transform 부모(group) 아래에 두어 부모 잇기도 같은 식으로 맞춥니다(코드 쪽도 addChild 뒤 지역 값).
// 검사: 두 절반의 모든 바이트가 같음, 그려진 픽셀이 넉넉히 있음, 장이 READY·칸 오류 0·풀 수가 맞음.
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_pack_format.h"
#include "../../src/core/yr_update.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_stage_scene.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_string.h"

namespace yr {
    namespace {
        /// 블록의 머티리얼 애셋: 글자 값으로 만든 LitMaterial.
        class StageBlockMaterial : public LitMaterial {};

        struct StageBlockMaterialValues {
            float v[9] = {};
        };
    }

    template<> struct AssetLoader<StageBlockMaterial> {
        static constexpr AssetType TYPE = AssetType::MATERIAL;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Context = const LitPipeline*;
        using Staged = StageBlockMaterialValues;
        static bool checkContext(const Context& context) { return context && context->isCreated(); }
        static bool dependencies(const Context&, const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(const Context&, Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            const String text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            const char* p = text.cStr();
            for (int i = 0; i < 9; ++i) {
                char* end = nullptr;
                out->v[i] = std::strtof(p, &end);
                if (end == p) { *detail = 1; return false; }
                p = end;
            }
            return true;
        }
        template<bool MT> static bool create(const Context& context, Staged&& s, const detail::AssetDepsOf<MT>&, StageBlockMaterial* out, uint32_t* detail) {
            const bool ok = out->create(*context, LitMode::SOLID) && out->setBaseColor(vec4(s.v[0], s.v[1], s.v[2], s.v[3])) && out->setMetallic(s.v[4]) &&
                            out->setRoughness(s.v[5]) && out->setEmissive(vec3(s.v[6], s.v[7], s.v[8]));
            *detail = ok ? 0 : 2;
            return ok;
        }
    };

    namespace {
        // 코드 쪽과 같은 값(소수는 float 로 정확히 같은 글자)
        const char* const STAGE_TEXT = R"({ "stage": 1, "nodes": [
  { "key": "floor", "parts": [
      { "type": "Transform", "position": [0, -0.6, 10] },
      { "type": "RenderItem", "mesh": "yr:plane 10 15", "material": "stage/mats/floor", "motion": "STATIC",
        "boundsMin": [-10, -0.01, -15], "boundsMax": [10, 0.01, 15] } ] },
  { "key": "box1", "parts": [
      { "type": "Transform", "position": [-1.4, 0, 6.5], "rotation": [0, 0.19866933, 0, 0.98006658] },
      { "type": "RenderItem", "mesh": "yr:box 0.6 0.6 0.6", "material": "stage/mats/red", "motion": "STATIC",
        "boundsMin": [-0.9, -0.9, -0.9], "boundsMax": [0.9, 0.9, 0.9] } ] },
  { "key": "group", "parts": [ { "type": "Transform", "position": [0.5, 0, 0.5] } ],
    "children": [
      { "key": "box2", "parts": [
          { "type": "Transform", "position": [1.1, 0, 7.5], "rotation": [0, 0.38941833, 0, 0.92106099] },
          { "type": "RenderItem", "mesh": "yr:box 0.6 0.6 0.6", "material": "stage/mats/gold", "motion": "STATIC",
            "boundsMin": [-0.9, -0.9, -0.9], "boundsMax": [0.9, 0.9, 0.9] } ] } ] },
  { "key": "sun", "parts": [
      { "type": "Transform", "rotation": [0.35, 0.1, 0.05, 0.92963434] },
      { "type": "Light", "kind": "DIRECTIONAL", "intensity": 1.2, "color": [1, 0.95, 0.85] } ] },
  { "key": "lamp", "parts": [
      { "type": "Transform", "position": [-2.6, 1.2, 5.2] },
      { "type": "Light", "kind": "POINT", "range": 6, "intensity": 5, "color": [1, 0.5, 0.3] } ] },
  { "key": "cam", "parts": [
      { "type": "Transform", "position": [0, 2, -1], "rotation": [0.14943813, 0, 0, 0.98877108] },
      { "type": "Camera", "fovY": 0.9, "near": 0.1, "far": 100 } ] }
] })";

        struct Mat { const char* path; float v[9]; };
        const Mat MATS[3] = {
            { "stage/mats/floor", { 0.7f, 0.7f, 0.65f, 1, 0.0f, 0.8f, 0, 0, 0 } },
            { "stage/mats/red", { 0.9f, 0.2f, 0.15f, 1, 0.0f, 0.35f, 0, 0, 0 } },
            { "stage/mats/gold", { 0.95f, 0.8f, 0.4f, 1, 1.0f, 0.25f, 0.1f, 0.05f, 0 } },
        };

        class StageBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~StageBlock() override {
                if (target) { target->setRecorder(nullptr); }
                if (codeNode) { codeView.removeTarget(codeNode.get()); }
                if (stageNode) { stageView.removeTarget(stageNode.get()); }
                // 장의 엔티티는 다음 수거 패스에서 떨어지고, 그때 풀 칸·메시가 놓입니다(풀은 컴포넌트가 함께 쥠).
                stage.unload();
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                return po;
            }

            bool setup(PassGraph& node) override {
                target = &node;
                W = node.getPass().width();
                H = node.getPass().height();
                if (W < 64 || H < 64 || (W & 1u)) { YR_LOG("[stage] size must be at least 64x64 with an even width\n"); return false; }
                half = W / 2;
                if (!lit.create(LitOutput::TONEMAPPED)) { YR_LOG("[stage] LitPipeline::create (%u)\n", unsigned(Graphics::lastResult())); return false; }
                if (!buildCode() || !buildStage()) { return false; }
                for (View3D* v : { &codeView, &stageView }) {
                    v->setExposure(0.8f);
                }
                codeView.addScene(&codeScene);
                stageView.addScene(&stageScene);

                // 절반마다 forward(깊이 선행 → 불투명), 누적은 RGBA8_UNORM(셰이더가 톤 매핑·sRGB 인코딩)
                UniquePtr<PassGraph>* nodes[2] = { &codeNode, &stageNode };
                View3D* views[2] = { &codeView, &stageView };
                Texture results[2];
                for (int i = 0; i < 2; ++i) {
                    RenderPassCreationOptions fo;
                    fo.width = half;
                    fo.height = H;
                    fo.color[0].format = TextureFormat::RGBA8_UNORM;
                    fo.color[0].sampledAfter = true;
                    fo.depth.format = TextureFormat::D32_FLOAT;
                    RenderPass fp = Graphics::createRenderPass(fo);
                    if (!fp) { YR_LOG("[stage] pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                    *nodes[i] = makeUnique<PassGraph>(fp);
                    if (!views[i]->addTarget(nodes[i]->get(), 0, lit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[stage] addTarget\n"); return false; }
                    results[i] = fp.colorTarget(0);
                }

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
                const Texture* list[2] = { &results[0], &results[1] };
                ShaderResourceSetCreationOptions bs;
                bs.shader = &blitFs;
                bs.set = 0;
                bs.textures = list;
                bs.textureCount = 2;
                blitSet = blit ? Graphics::createShaderResourceSet(bs) : ShaderResourceSet();
                if (!blitSet) { YR_LOG("[stage] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                node.setRecorder(this);
                node.setPredecessor(0, codeNode.get());
                node.setPredecessor(1, stageNode.get());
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
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[stage] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* p = static_cast<const uint8_t*>(r.data);
                uint32_t diff = 0, drawn = 0, firstX = 0, firstY = 0;
                int worst = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < half; ++x) {
                        const uint8_t* a = p + (size_t(y) * W + x) * 4;
                        const uint8_t* b = p + (size_t(y) * W + x + half) * 4;
                        bool same = true;
                        for (int c = 0; c < 4; ++c) {
                            const int d = std::abs(int(a[c]) - int(b[c]));
                            worst = yr::max(worst, d);
                            same = same && d == 0;
                        }
                        if (!same && diff++ == 0) { firstX = x; firstY = y; }
                        drawn += (a[0] | a[1] | a[2]) > 8 ? 1u : 0u;
                    }
                }
                const uint32_t total = half * H;
                YR_LOG("[stage] frame %u: differing pixels %u of %u (first %u,%u, max byte diff %d), drawn %u, stage failures %u nodes %u items %u lights %u\n",
                       frame, diff, total, firstX, firstY, worst, drawn, stage.failures(), unsigned(stage.nodeCount()), stats.itemsRegistered, stats.lightsRegistered);
                return diff == 0 && drawn > total / 4 && stageOk;
            }

        private:
            static Mesh makeQuads(const vec3* centers, const vec3* us, const vec3* vs, const vec3* ns, int faces) {
                struct V { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
                Array<V> vtx;
                Array<uint16_t> idx;
                for (int f = 0; f < faces; ++f) {
                    const vec3 c = centers[f], u = us[f], v = vs[f], n = ns[f];
                    const vec3 corner[4] = { c - u - v, c + u - v, c + u + v, c - u + v };
                    const uint16_t b = uint16_t(vtx.size());
                    for (int i = 0; i < 4; ++i) { vtx.pushBack({ corner[i].x, corner[i].y, corner[i].z, n.x, n.y, n.z, float(i == 1 || i == 2), float(i >= 2), 0, 0, 0, 1 }); }
                    const uint16_t q[6] = { b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3) };
                    idx.insert(idx.end(), q, q + 6);
                }
                MeshCreationOptions mo;
                mo.vertices = vtx.data(); mo.vertexCount = uint32_t(vtx.size()); mo.vertexStride = sizeof(V);
                mo.indices = idx.data(); mo.indexCount = uint32_t(idx.size()); mo.indexSize = 2;
                return Graphics::createMesh(mo);
            }

            void place(RenderItem3D<>& it, Transform3D<>& t, const Mesh& m, uint32_t count, const vec3& half_, LitMaterial* material) {
                it.setLocalAABB(AABB3D(vec4(-half_.x, -half_.y, -half_.z, 0), vec4(half_.x, half_.y, half_.z, 0)));
                it.setMotion(SceneMotion::STATIC);
                it.setMaterial(material);
                SceneGeometry g; g.mesh = m; g.count = count;
                it.setGeometry(g);
                it.source.attachTo(&t);
                codeScene.add(&it);
            }

            /// 왼쪽: 지금 블록들의 손 배치 꼴.
            bool buildCode() {
                bool ok = true;
                for (int i = 0; i < 3; ++i) {
                    const float* v = MATS[i].v;
                    ok = ok && mats[i].create(lit, LitMode::SOLID) && mats[i].setBaseColor(vec4(v[0], v[1], v[2], v[3])) && mats[i].setMetallic(v[4]) &&
                         mats[i].setRoughness(v[5]) && mats[i].setEmissive(vec3(v[6], v[7], v[8]));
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
                if (!ok || !floorMesh || !boxMesh) { YR_LOG("[stage] code materials or meshes (%u)\n", unsigned(Graphics::lastResult())); return false; }
                floorT.setLocalPosition(vec3(0, -0.6f, 10.0f));
                floorItem.setLocalAABB(AABB3D(vec4(-10, -0.01f, -15, 0), vec4(10, 0.01f, 15, 0)));
                floorItem.setMotion(SceneMotion::STATIC);
                floorItem.setMaterial(&mats[0]);
                { SceneGeometry g; g.mesh = floorMesh; g.count = 6; floorItem.setGeometry(g); }
                floorItem.source.attachTo(&floorT);
                codeScene.add(&floorItem);
                box1T.setLocalPosition(vec3(-1.4f, 0.0f, 6.5f));
                box1T.setLocalRotation(quat(0, 0.19866933f, 0, 0.98006658f));
                place(box1, box1T, boxMesh, 36, vec3(0.9f, 0.9f, 0.9f), &mats[1]);
                // 장과 같은 차례: 부모에 잇고(전역 보존) 지역 값을 넣음
                groupT.setLocalPosition(vec3(0.5f, 0.0f, 0.5f));
                groupT.addChild(&box2T);
                box2T.setLocalPosition(vec3(1.1f, 0.0f, 7.5f));
                box2T.setLocalRotation(quat(0, 0.38941833f, 0, 0.92106099f));
                place(box2, box2T, boxMesh, 36, vec3(0.9f, 0.9f, 0.9f), &mats[2]);

                sunT.setLocalRotation(quat(0.35f, 0.1f, 0.05f, 0.92963434f));
                sun.setType(LightType::DIRECTIONAL); sun.setIntensity(1.2f); sun.setColor(vec3(1.0f, 0.95f, 0.85f));
                sun.source.attachTo(&sunT);
                lampT.setLocalPosition(vec3(-2.6f, 1.2f, 5.2f));
                lamp.setType(LightType::POINT); lamp.setRange(6.0f); lamp.setIntensity(5.0f); lamp.setColor(vec3(1.0f, 0.5f, 0.3f));
                lamp.source.attachTo(&lampT);
                codeScene.addLight(&sun);
                codeScene.addLight(&lamp);
                codeScene.setAmbient(vec3(0.08f, 0.09f, 0.12f), vec3(0.03f, 0.02f, 0.015f));
                camT.setLocalPosition(vec3(0, 2.0f, -1.0f));
                camT.setLocalRotation(quat(0.14943813f, 0, 0, 0.98877108f));
                codeView.camera.attachTo(&camT);
                codeView.setPerspective(0.9f, 0.1f, 100.0f);
                return true;
            }

            /// 오른쪽: 장 파일(메모리 팩).
            bool buildStage() {
                static Array<uint8_t> pack;   // 팩은 떼지 않으므로 프로그램 끝까지
                static bool attached = false;
                if (!attached) {
                    makePack(&pack);
                    if (!attachAssetPack(pack.data(), pack.size())) { YR_LOG("[stage] attachAssetPack (reason %u)\n", unsigned(lastAssetReason())); return false; }
                    attached = true;
                }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;
#else
                const uint32_t threads = 2;
#endif
                assets = makeUnique<AssetManager>(threads);
                assets->addLoader<StageRecord>();
                if (!assets->addLoader<StageBlockMaterial>(&lit)) { YR_LOG("[stage] addLoader<StageBlockMaterial>\n"); return false; }
                if (!context.registerParts<StageBlockMaterial>(registry)) { YR_LOG("[stage] registerParts\n"); return false; }
                stageScene.setAmbient(vec3(0.08f, 0.09f, 0.12f), vec3(0.03f, 0.02f, 0.015f));
                if (!stage.loadSync(*assets, "stage/scene.yrstage", registry)) {
                    YR_LOG("[stage] loadSync state %u reason %u result %u detail %u\n", unsigned(stage.state()), unsigned(stage.lastReason()),
                           unsigned(stage.loadResult()), stage.loadDetail());
                    return false;
                }
                stats = context.stats();
                stageOk = stage.failures() == 0 && stats.transforms == 7 && stats.itemsRegistered == 3 && stats.lightsRegistered == 2 && stats.shapes == 2;
                if (!stageOk) {
                    YR_LOG("[stage] stage failures %u reason %u result %u, pool transforms %u items %u/%u lights %u/%u shapes %u\n", stage.failures(),
                           unsigned(stage.lastReason()), unsigned(stage.loadResult()), stats.transforms, stats.itemsRegistered, stats.items,
                           stats.lightsRegistered, stats.lights, stats.shapes);
                }
                const auto cam = stage.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
                if (!cam || !cam->applyTo(stageView)) { YR_LOG("[stage] camera\n"); return false; }
                return true;
            }

            static void makePack(Array<uint8_t>* pack) {
                // 항목은 (타입, 경로) 순: MATERIAL(경로 순) → STAGE
                struct File { AssetType type; const char* path; String bytes; };
                Array<File> files;
                for (const Mat& m : MATS) {
                    char text[256];
                    std::snprintf(text, sizeof(text), "%.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g", m.v[0], m.v[1], m.v[2], m.v[3], m.v[4], m.v[5], m.v[6], m.v[7], m.v[8]);
                    files.pushBack({ AssetType::MATERIAL, m.path, text });
                }
                files.pushBack({ AssetType::STAGE, "stage/scene.yrstage", STAGE_TEXT });
                for (size_t i = 0; i < files.size(); ++i) {
                    for (size_t j = i + 1; j < files.size(); ++j) {
                        const bool less = files[j].type != files[i].type ? uint32_t(files[j].type) < uint32_t(files[i].type)
                                                                         : std::strcmp(files[j].path, files[i].path) < 0;
                        if (less) { std::swap(files[i], files[j]); }
                    }
                }
                String chars("st", 3);   // 묶음 이름 "st" + NUL
                Array<uint32_t> pathAt;
                for (const File& f : files) { pathAt.pushBack(uint32_t(chars.size())); chars.append(f.path); chars.pushBack('\0'); }
                const uint32_t n = uint32_t(files.size());
                const size_t tables = sizeof(PackFileHeader) + sizeof(PackBundle) + sizeof(PackRegion) + n * sizeof(PackEntry) + chars.size();
                const size_t dataAt = (tables + 7) & ~size_t(7);
                size_t raw = 0;
                for (const File& f : files) { raw += f.bytes.size(); }
                pack->assign(dataAt + raw, 0);
                PackFileHeader h{ PACK_FILE_MAGIC, PACK_FILE_VERSION, pack->size(), 1, 1, n, uint32_t(chars.size()) };
                PackBundle bu{ 0, 2, 0, 1 };
                PackRegion rg{ PackCodec::NONE, 0, dataAt, raw, raw };
                size_t at = sizeof(h);
                std::memcpy(pack->data(), &h, sizeof(h));
                std::memcpy(pack->data() + at, &bu, sizeof(bu)); at += sizeof(bu);
                std::memcpy(pack->data() + at, &rg, sizeof(rg)); at += sizeof(rg);
                uint64_t off = 0;
                for (uint32_t i = 0; i < n; ++i) {
                    const size_t len = files[i].bytes.size();
                    const PackEntry e{ files[i].type, pathAt[i], uint32_t(std::strlen(files[i].path)), 0, off, len };
                    std::memcpy(pack->data() + at, &e, sizeof(e)); at += sizeof(e);
                    std::memcpy(pack->data() + dataAt + off, files[i].bytes.data(), len);
                    off += len;
                }
                std::memcpy(pack->data() + at, chars.data(), chars.size());
            }

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, half = 0;
            LitPipeline lit;
            // 왼쪽(코드)
            Scene3D<> codeScene;
            View3D codeView;
            LitMaterial mats[3];
            Mesh floorMesh, boxMesh;
            Transform3D<> floorT, box1T, groupT, box2T, sunT, lampT, camT;
            RenderItem3D<> floorItem, box1, box2;
            SceneLight<> sun, lamp;
            // 오른쪽(장). 소멸 순서: stage(엔티티) → 수거 → context(풀) → stageScene
            Scene3D<> stageScene;
            View3D stageView;
            UniquePtr<AssetManager> assets;
            StageRegistry registry;
            StageSceneContext context{ &stageScene };
            Stage stage;
            StageSceneContext::Stats stats;
            bool stageOk = false;
            UniquePtr<PassGraph> codeNode, stageNode;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;
        };
    }

    GpuTestBlock* createStageBlock() { return new StageBlock(); }
}
