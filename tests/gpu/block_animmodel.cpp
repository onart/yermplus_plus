// animmodel 블록(spec-58 AN5): 런타임 glTF(GltfImporter)로 가져온 스킨 모델을 Animator3D 로 움직여 그립니다 — 가져오기 → 펼치기 →
// 애니메이션 → 스킨(컴퓨트·정점 두 길) 끝까지.
//   원본  Khronos 표본 CesiumMan(골격 1, 클립 1)·Fox(골격 1, 클립 Survey·Walk·Run) .glb 를 굽지 않고 BLOB 팩(gputest_gltfsrc)에서.
//   구조  클립 수·이름(findClip — 구운 이름 "<번호>_<이름>", 번호 없는 "run" 은 없음), spawnAnimated(씬 없는 맥락에 — 뿌리 엔티티에 Animator3D, 첫 클립, 스킨 노드, 닿는 노드 > 0).
//   그림  TONEMAPPED lit(그림자 맵)·직교 카메라. 같은 결과를 네 번 spawn — 왼쪽 반(CesiumMan·Fox)은 Skinning(컴퓨트)으로, 오른쪽 반은
//         Skinning 없이(정점 셰이더 스키닝 — 머티리얼 스킨 판 사본) bindSpawned. 오른쪽은 정확히 반 화면(320 픽셀)만큼 옮겨 놓습니다.
//         Animator 는 블록이 쥐고 고정 dt(1/30 초)로 update — 그림이 실제 시간에 기대지 않음. Fox 는 Walk 로 시작해 frame 20 에 Run 으로
//         0.5 초 crossFade(frame 30 = 섞는 중, 45 = 끝남 — update 에서 확인).
//   검사  왼쪽 반 = 오른쪽 반(성분 차 > 12 인 픽셀 ≤ 덮인 픽셀의 2% 와 60 중 큰 것 — 두 길의 부동소수 차·가장자리), 덮인 픽셀이 반마다 > 1500.
//         백엔드끼리는 testrec 이 vulkan 그림과 견줍니다.
//   컴퓨트가 없는 백엔드(GLES 3.0·WebGL2)는 왼쪽도 정점 길이 됩니다(Animator 가 고름) — 두 반이 같은 길이라 검사는 그대로.
// 판 animmodel_rt(YR_ANIM_RT=1): RAY_QUERY lit(HDR 출력만 — 대상 RGBA16_FLOAT)으로 CesiumMan(컴퓨트, 왼쪽 1/4)과 뒤 벽을 그립니다. 방향광이 옆으로 기울어 그림자가 벽의
//   오른쪽 반에 떨어집니다(빛에 y 성분이 없고 카메라가 직교라 줄 y 의 그림자는 같은 줄 y 의 모델에서만 옴). 빛은 거의 카메라 축(기울기
//   0.25, 벽이 멀어 반 화면 옮겨짐)이고 모델은 옆모습이라 그림자 줄 폭 ≈ 모델 줄 폭(깊이에 따른 밀림만큼 다름). 검사: 줄마다 왼쪽 반의 모델
//   픽셀 수와 오른쪽 반의 그림자 픽셀 수 — 있고 없음이 다른 줄 ≤ 4, 수 차의 합 ≤ 모델 픽셀의 20%(vulkan 통과 0 줄·9~11%). 스킨 BLAS 가
//   자세를 따라 refit 되지 않으면(첫 빌드 뒤 refit 을 멈춘 돌연변이: frame 15·45 가 3~13 줄·27~34% 로 실패, 30 은 걷는 주기가 첫 프레임과
//   거의 같은 자세라 통과) 다리 줄이 어긋납니다. RAY_QUERY 가 없는 백엔드는 건너뜁니다(skipped).
// 판 animmodel_bounds(YR_ANIM_BOUNDS=1, 앱 요청 E39): 뿌리 관절이 x 로 10 m 가는 작은 스킨 모델(skin_mover_glb.h)을 화면 밖에 놓아, 움직인 뒤의 자리만
//   화면에 보입니다. 왼쪽 반 컴퓨트·오른쪽 반 정점 길. frame < BOUNDS_OLD_FRAME 은 펼치기가 넣은 경계(모델에 구운 스킨 경계) 그대로 — 두 반 모두
//   그려져야 하고, 그 뒤는 메시 경계(수리 전)로 바꿔 두 반 모두 사라져야 합니다(시험이 컬링을 실제로 거치는지). 프레임 10·30.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/platform/yr_file.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/math/yr_math.h"
#include "../../src/scene/yr_animator3d.h"
#include "../../src/scene/yr_gltf_importer.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_scene.h"
#include "../../src/scene/yr_skinning.h"
#include "../../src/scene/yr_stage_scene.h"
#include "skin_mover_glb.h"
#include "yr_gputest_gltfsrc_yrpack.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t W = 640, H = 360;
        constexpr float ORTHO_H = 4.0f;
        constexpr float HALF_W = ORTHO_H * float(W) / float(H) * 0.5f;   // 반 화면의 세계 폭(= 320 픽셀)
        constexpr uint64_t DT_NS = 33333333;
        constexpr uint32_t FADE_FRAME = 20;
        constexpr uint64_t FADE_NS = 500000000;
        constexpr uint32_t BOUNDS_OLD_FRAME = 20;
        const uint8_t CLEAR[4] = { 40, 44, 52, 255 };
        // rt 판: 모델 z 5, 벽 z WALL_Z, 빛 기울기 RT_SLOPE(x/z) — 그림자가 x 로 반 화면 옮겨짐. 기울기가 작아 깊이에 따른 밀림이 작음
        // (모델 두께 ~0.6 → ~0.15, 13 픽셀)
        constexpr float RT_SLOPE = 0.25f;
        constexpr float WALL_Z = 5.0f + HALF_W / RT_SLOPE;

        bool readSource(void*, StringView path, Array<uint8_t>* out) {
            *out = readAsset(AssetType::BLOB, ("g/" + String(path)).cStr());
            return !out->empty();
        }

        /// 표본 하나: 가져온 결과 + 그린 사본 둘(왼쪽 컴퓨트·오른쪽 정점).
        struct Sample {
            GltfImportResult imported;
            Array<const MeshAsset*> meshes;
            Transform3D<> root[2];
            Array<Entity> spawned[2];
            Animator3D animator[2];
        };

        class AnimModelBlock final : public GpuTestBlock {
        public:
            ~AnimModelBlock() override {
                if (node) {
                    view.removeTarget(node);
                    if (rt) { node->setPredecessor(-6, nullptr); }
                    node->setPredecessor(-7, nullptr);
                }
                for (Sample* s : { &cesium, &fox }) {
                    for (int h = 0; h < 2; ++h) { for (Entity& e : s->spawned[h]) { e.destroy(); } }
                }
                if (wallAdded) { scene.remove(&wall); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po = GpuTestBlock::passOptions();
                po.depth.format = TextureFormat::D32_FLOAT;
                if (std::getenv("YR_ANIM_RT")) { po.color[0].format = TextureFormat::RGBA16_FLOAT; }   // RAY_QUERY lit 은 HDR 출력만
                for (int i = 0; i < 4; ++i) { po.color[0].clear[i] = float(CLEAR[i]) / 255.0f; }
                return po;
            }

            bool setup(PassGraph& target) override {
                if (target.getPass().width() != W || target.getPass().height() != H) { YR_LOG("[animmodel] size must be 640x360\n"); return false; }
                rt = std::getenv("YR_ANIM_RT") != nullptr;
                boundsOnly = !rt && std::getenv("YR_ANIM_BOUNDS") != nullptr;
                if (rt && !Graphics::supports(GfxFeature::RAY_QUERY)) {
                    YR_LOG("[animmodel] animmodel_rt: no RAY_QUERY on this backend (reason %u)\n", unsigned(Graphics::lastReason()));
                    skipped = true;
                    GpuTest::skipped("RAY_QUERY");
                    return true;
                }
                if (rt && !Graphics::supportsFormat(TextureFormat::RGBA16_FLOAT, FormatUsage::COLOR_TARGET)) { YR_LOG("[animmodel] RGBA16_FLOAT unsupported\n"); return false; }
                if (rt && !Skinning::supported()) { YR_LOG("[animmodel] animmodel_rt: RAY_QUERY without compute skinning\n"); return false; }
                if (!attachAssetPack(yr_gputest_gltfsrc_yrpack, yr_gputest_gltfsrc_yrpack_size)) {
                    YR_LOG("[animmodel] attachAssetPack gltfsrc (reason %u)\n", unsigned(lastAssetReason()));
                    return false;
                }
                if (!lit.create(rt ? LitOutput::HDR : LitOutput::TONEMAPPED, rt ? LitShadowMode::RAY_QUERY : LitShadowMode::SHADOW_MAP, LitVertexFormat::FLOAT)) {
                    YR_LOG("[animmodel] LitPipeline::create (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                if (boundsOnly) { return setupBounds(target); }
                if (!importModel(cesium, "CesiumMan.glb", "an/cesium", 1) || (!rt && !importModel(fox, "Fox.glb", "an/fox", 3))) { return false; }
                const GltfImportedClip* walk = rt ? nullptr : fox.imported.findClip("1_walk");
                run = rt ? nullptr : fox.imported.findClip("2_run");
                if (!rt && (!fox.imported.findClip("0_survey") || !walk || !run || fox.imported.findClip("run"))) { YR_LOG("[animmodel] Fox clip names\n"); return false; }
                if (!rt && (fox.imported.clips[0].sourceName != "Survey" || walk->sourceName != "Walk" || run->sourceName != "Run" ||
                            !cesium.imported.clips[0].sourceName.empty())) { YR_LOG("[animmodel] clip source names\n"); return false; }
                if (!rt && !checkSpawnAnimated()) { return false; }   // rt 판은 건너뜀(정점 스킨 판은 RAY_QUERY 머티리얼이 없음 — 컴퓨트 길만)

                stageContext = makeUnique<StageSceneContext>(&scene);
                // 놓기: CesiumMan 은 서 있고(1.5 배 — 높이 ~2.2) Fox 는 옆모습(0.011 배 — 길이 ~1.6), 각자 반 화면 안
                const float cesX = rt ? -HALF_W * 0.5f : -HALF_W * 0.8f;
                for (int h = 0; h < (rt ? 1 : 2); ++h) {
                    const float dx = h ? HALF_W : 0.0f;
                    // rt: 옆모습(걷는 다리가 벌어짐 — 거의 축 방향 빛의 그림자도 옆모습)
                    if (!place(cesium, h, vec3(cesX + dx, -1.7f, 5.0f), 1.5f, quat::rotation(vec3(0, 1, 0), rt ? 1.5707963f : 0.0f))) { return false; }
                    if (!rt && !place(fox, h, vec3(-HALF_W * 0.42f + dx, -1.0f, 5.0f), 0.011f, quat::rotation(vec3(0, 1, 0), 1.2f))) { return false; }
                    cesium.animator[h].setClip(cesium.imported.clips[0].clip.get(), AnimLoop::REPEAT);
                    cesium.animator[h].start();
                    if (!rt) {
                        fox.animator[h].clip = walk->clip;
                        fox.animator[h].setClip(walk->clip.get(), AnimLoop::REPEAT);
                        fox.animator[h].start();
                    }
                }
                const uint32_t jobs = skinning.jobCount();
                YR_LOG("[animmodel] placed: skinning jobs %u (compute %s), cesium skinned nodes %u/%u, fox %u/%u\n", jobs,
                       Skinning::supported() ? "yes" : "no", cesium.animator[0].skinnedNodeCount(), rt ? 0u : cesium.animator[1].skinnedNodeCount(),
                       rt ? 0u : fox.animator[0].skinnedNodeCount(), rt ? 0u : fox.animator[1].skinnedNodeCount());
                if (cesium.animator[0].skinnedNodeCount() == 0 || (!rt && fox.animator[1].skinnedNodeCount() == 0)) { return false; }
                if (Skinning::supported() && jobs == 0) { YR_LOG("[animmodel] compute skinning made no jobs\n"); return false; }

                // 빛·카메라
                scene.setAmbient(vec3(0.3f, 0.3f, 0.32f), vec3(0.12f, 0.12f, 0.12f));
                vec3 d = rt ? vec3(RT_SLOPE, 0.0f, 1.0f) : vec3(0.35f, -0.5f, 1.0f);   // 빛이 가는 쪽(rt: 벽까지 가며 x 로 반 화면)
                d = d / d.length();
                const vec3 z(0, 0, 1);
                const vec3 axis(z.y * d.z - z.z * d.y, z.z * d.x - z.x * d.z, z.x * d.y - z.y * d.x);
                sunT.setLocalRotation(quat::rotation(axis / axis.length(), std::atan2(axis.length(), z.dot(d))));
                sun.setType(LightType::DIRECTIONAL);
                sun.setIntensity(rt ? 2.0f : 1.6f);
                sun.setColor(vec3(1, 1, 1));
                sun.source.attachTo(&sunT);
                scene.addLight(&sun);
                if (rt && !buildWall()) { return false; }
                view.addScene(&scene);
                view.camera.attachTo(&camT);
                view.setOrthographic(ORTHO_H, 0.1f, 50.0f);
                node = &target;
                if (Skinning::supported()) { target.setPredecessor(-7, &skinning); }
                if (rt) {
                    if (!accel.setScene(&scene)) { YR_LOG("[animmodel] SceneAccelBuilder::setScene\n"); return false; }
                    accel.setPredecessor(1, &skinning);   // 0 은 setScene 이 씬 자리로 씀
                    target.setPredecessor(-6, &accel);
                }
                if (!view.addTarget(&target, 0, lit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[animmodel] addTarget\n"); return false; }
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                if (boundsOnly) {
                    for (int h = 0; h < 2; ++h) { cesium.animator[h].update(DT_NS, cesium.spawned[h][0]); }
                    if (frame == BOUNDS_OLD_FRAME) {
                        const MeshBounds& b = cesium.meshes[0]->bounds();
                        for (RenderItem3D<>* it : moverItems) {
                            it->setLocalAABB(AABB3D(vec4(b.aabbMin[0], b.aabbMin[1], b.aabbMin[2], 0), vec4(b.aabbMax[0], b.aabbMax[1], b.aabbMax[2], 0)));
                        }
                    }
                    return;
                }
                for (int h = 0; h < (rt ? 1 : 2); ++h) {
                    if (!rt && frame == FADE_FRAME) { fox.animator[h].crossFade(run->clip, AnimLoop::REPEAT, FADE_NS); }
                    cesium.animator[h].update(DT_NS, cesium.spawned[h][0]);
                    if (!rt) { fox.animator[h].update(DT_NS, fox.spawned[h][0]); }
                }
                if (!rt && (frame == 30 || frame == 45)) {
                    const AnimPlayer& p = fox.animator[0].player;
                    const bool want = frame == 30;
                    YR_LOG("[animmodel] frame %u: fox fading %u weight %.3f clip %s\n", frame, unsigned(p.fading()), double(p.fadeWeight()),
                           p.clip() ? p.clip()->name().cStr() : "-");
                    if (p.fading() != want || p.clip() != run->clip.get() || fox.animator[1].player.fading() != want) { bad = true; }
                }
            }

            bool passed() const override { return !bad; }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (r.width != W || r.height != H || r.format != (rt ? TextureFormat::RGBA16_FLOAT : TextureFormat::RGBA8_UNORM)) {
                    YR_LOG("[animmodel] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                if (rt) { return checkShadow(frame, static_cast<const uint16_t*>(r.data)); }
                if (boundsOnly) {
                    const uint8_t* px = static_cast<const uint8_t*>(r.data);
                    uint32_t covered[2] = { 0, 0 };
                    for (uint32_t y = 0; y < H; ++y) { for (uint32_t x = 0; x < W; ++x) { covered[x >= W / 2] += differs(px + (size_t(y) * W + x) * 4, CLEAR, 2); } }
                    const bool shown = frame < BOUNDS_OLD_FRAME;
                    const bool ok = shown ? covered[0] > 1500 && covered[1] > 1500 : covered[0] == 0 && covered[1] == 0;
                    YR_LOG("[animmodel] bounds frame %u (%s): covered left %u right %u%s\n", frame, shown ? "skin bounds" : "mesh bounds", covered[0], covered[1], ok ? "" : " WRONG");
                    return ok;
                }
                return checkHalves(frame, static_cast<const uint8_t*>(r.data));
            }

        private:
            bool setupBounds(PassGraph& target) {
                if (!importModel(cesium, nullptr, "an/mover", 1)) { return false; }
                stageContext = makeUnique<StageSceneContext>(&scene);
                for (int h = 0; h < 2; ++h) {
                    if (!place(cesium, h, vec3((h ? HALF_W : -HALF_W) * 0.5f - SKIN_MOVER_DISTANCE, 0.0f, 5.0f), 1.0f, quat::rotation(vec3(0, 1, 0), 0.0f))) { return false; }
                    cesium.animator[h].setClip(cesium.imported.clips[0].clip.get(), AnimLoop::ONCE);
                    cesium.animator[h].start();
                    if (cesium.animator[h].skinnedNodeCount() != 1) { YR_LOG("[animmodel] bounds: not skinned\n"); return false; }
                    for (Entity& e : cesium.spawned[h]) {
                        const auto r = e.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
                        if (r) { for (RenderItem3D<>* it : r->items) { moverItems.pushBack(it); } }
                    }
                }
                if (moverItems.size() != 2) { YR_LOG("[animmodel] bounds: items %u\n", unsigned(moverItems.size())); return false; }
                scene.setAmbient(vec3(0.6f, 0.6f, 0.6f), vec3(0.6f, 0.6f, 0.6f));
                view.addScene(&scene);
                view.camera.attachTo(&camT);
                view.setOrthographic(ORTHO_H, 0.1f, 50.0f);
                node = &target;
                if (Skinning::supported()) { target.setPredecessor(-7, &skinning); }
                if (!view.addTarget(&target, 0, lit.passes(), LitPipeline::PASS_COUNT)) { YR_LOG("[animmodel] addTarget\n"); return false; }
                return true;
            }

            /// file 이 nullptr 이면 코드로 지은 skin_mover_glb.
            bool importModel(Sample& s, const char* file, const char* path, uint32_t clipCount) {
                GltfImporter importer(1);
                GltfImportOptions o;
                o.path = path;
                o.lit = &lit;
                o.read = readSource;
                bool fired = false;
                const GltfImportOrder id = importer.importGltf(file ? readAsset(AssetType::BLOB, ("g/" + String(file)).cStr()) : skinMoverGlb(), o, [&](GltfImportResult&& r) {
                    s.imported = std::move(r);
                    fired = true;
                });
                if (!file) { file = "mover"; }
                if (id == 0 || !importer.wait(id) || !fired || !s.imported.ok()) {
                    YR_LOG("[animmodel] %s import: status %u detail %u %s\n", file, unsigned(s.imported.status), s.imported.detail, s.imported.error.cStr());
                    return false;
                }
                for (const String& w : s.imported.warnings) { YR_LOG("[animmodel] %s warning: %s\n", file, w.cStr()); }
                const ModelAsset& m = *s.imported.model;
                String names;
                for (const GltfImportedClip& c : s.imported.clips) {
                    names += names.empty() ? "" : ",";
                    names += c.clip->name();
                    if (s.imported.findClip(c.clip->name()) != &c) { YR_LOG("[animmodel] %s findClip(%s)\n", file, c.clip->name().cStr()); return false; }
                }
                YR_LOG("[animmodel] %s: nodes %u, meshes %u, skins %u, clips %u (%s)\n", file, m.nodeCount(), m.meshCount(), m.skinCount(),
                       unsigned(s.imported.clips.size()), names.cStr());
                if (s.imported.clips.size() != clipCount || m.skinCount() == 0) { return false; }
                for (uint32_t i = 0; i < m.meshCount(); ++i) { s.meshes.pushBack(s.imported.findMesh(m.mesh(i).path)->mesh.get()); }
                return true;
            }

            /// spawnAnimated: 씬 없는 맥락에 펼쳐 뿌리 엔티티의 Animator 를 봄.
            bool checkSpawnAnimated() {
                StageSceneContext loose(nullptr);
                Array<Entity> e;
                if (!cesium.imported.spawnAnimated(loose, ModelSpawnOptions(), &e, nullptr) || e.size() != cesium.imported.model->nodeCount()) {
                    YR_LOG("[animmodel] spawnAnimated (entities %u)\n", unsigned(e.size()));
                    return false;
                }
                const auto a = e[0].getComponent<Animator3D, 0, ANIMATOR3D_PRIORITY, Reap::MarkCompact>();
                const bool ok = a && a->rig() && a->clip.get() == cesium.imported.clips[0].clip.get() && a->player.clip() == a->clip.get() &&
                                !a->player.time().isPaused() && a->animatedNodeCount() > 0 && a->skinnedNodeCount() > 0;
                YR_LOG("[animmodel] spawnAnimated: animator %s, animated nodes %u, skinned nodes %u\n", ok ? "ok" : "WRONG", a ? a->animatedNodeCount() : 0u,
                       a ? a->skinnedNodeCount() : 0u);
                for (Entity& x : e) { x.destroy(); }
                return ok;
            }

            bool place(Sample& s, int h, const vec3& at, float scale, const quat& turn) {
                s.root[h].setLocalPosition(at);
                s.root[h].setLocalScale(vec3(scale, scale, scale));
                s.root[h].setLocalRotation(turn);
                ModelSpawnOptions o;
                o.parent = &s.root[h];
                o.motion = SceneMotion::DYNAMIC;
                if (!s.imported.spawn(*stageContext, o, &s.spawned[h])) { YR_LOG("[animmodel] spawn\n"); return false; }
                if (!s.animator[h].bindSpawned(*s.imported.model, s.meshes, s.spawned[h], h == 0 ? &skinning : nullptr)) {
                    YR_LOG("[animmodel] bindSpawned\n");
                    return false;
                }
                return true;
            }

            bool buildWall() {
                struct V { float p[3], n[3], uv[2], t[4]; };
                const V v[4] = {
                    { { -8, -4, WALL_Z }, { 0, 0, -1 }, { 0, 0 }, { 1, 0, 0, 1 } }, { { 8, -4, WALL_Z }, { 0, 0, -1 }, { 1, 0 }, { 1, 0, 0, 1 } },
                    { { 8, 4, WALL_Z }, { 0, 0, -1 }, { 1, 1 }, { 1, 0, 0, 1 } },   { { -8, 4, WALL_Z }, { 0, 0, -1 }, { 0, 1 }, { 1, 0, 0, 1 } },
                };
                const uint16_t idx[6] = { 0, 1, 2, 0, 2, 3 };
                MeshCreationOptions mo;
                mo.vertices = v;
                mo.vertexCount = 4;
                mo.vertexStride = sizeof(V);
                mo.indices = idx;
                mo.indexCount = 6;
                mo.indexSize = 2;
                wallMesh = Graphics::createMesh(mo);
                wallMaterial.setBaseColor(vec4(0.25f, 0.45f, 0.9f, 1));
                wallMaterial.setDoubleSided(true);
                if (!wallMesh || !wallMaterial.create(lit, LitMode::SOLID)) { YR_LOG("[animmodel] wall\n"); return false; }
                wall.setMaterial(&wallMaterial);
                SceneGeometry g;
                g.mesh = wallMesh;
                g.count = 6;
                wall.setGeometry(g);
                wall.setMotion(SceneMotion::STATIC);
                wall.setLocalAABB(AABB3D(vec4(-8, -4, WALL_Z, 0), vec4(8, 4, WALL_Z, 0)));
                wall.source.attachTo(&wallT);
                scene.add(&wall);
                wallAdded = true;
                return true;
            }

            static bool differs(const uint8_t* a, const uint8_t* b, int tol) {
                for (int c = 0; c < 3; ++c) { if (std::abs(int(a[c]) - int(b[c])) > tol) { return true; } }
                return false;
            }

            bool checkHalves(uint32_t frame, const uint8_t* px) {
                const uint32_t half = W / 2;
                uint32_t covered[2] = { 0, 0 }, diff = 0;
                int worst = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < half; ++x) {
                        const uint8_t* l = px + (size_t(y) * W + x) * 4;
                        const uint8_t* r = l + size_t(half) * 4;
                        covered[0] += differs(l, CLEAR, 2);
                        covered[1] += differs(r, CLEAR, 2);
                        if (differs(l, r, 12)) { ++diff; }
                        for (int c = 0; c < 3; ++c) { const int d = std::abs(int(l[c]) - int(r[c])); worst = d > worst ? d : worst; }
                    }
                }
                const uint32_t allow = covered[0] / 50 > 60 ? covered[0] / 50 : 60;
                const bool ok = covered[0] > 1500 && covered[1] > 1500 && diff <= allow;
                YR_LOG("[animmodel] frame %u: covered left %u right %u, differing %u (allowed %u, worst %d)%s\n", frame, covered[0], covered[1], diff, allow,
                       worst, ok ? "" : " WRONG");
                return ok;
            }

            /// HDR(RGBA16_FLOAT) 그림. 모델 픽셀 = 벽 밝은 색(왼쪽 위 구석)과 어느 성분이든 10% 넘게 다름, 그림자 픽셀 = 세 성분 합이 벽 밝은
            /// 색보다 30% 넘게 어두움.
            bool checkShadow(uint32_t frame, const uint16_t* px) {
                const uint32_t half = W / 2;
                float wallLit[4];
                halfToFloat4(wallLit, px + (size_t(4) * W + 4) * 4);
                const float wallSum = wallLit[0] + wallLit[1] + wallLit[2];
                uint32_t badRows = 0, model = 0, shadow = 0, sumDiff = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    uint32_t m = 0, s = 0;
                    for (uint32_t x = 0; x < half; ++x) {
                        float l[4], r[4];
                        halfToFloat4(l, px + (size_t(y) * W + x) * 4);
                        halfToFloat4(r, px + (size_t(y) * W + half + x) * 4);
                        bool diff = false;
                        for (int c = 0; c < 3; ++c) { diff = diff || std::fabs(l[c] - wallLit[c]) > 0.1f * wallLit[c] + 1e-3f; }
                        m += diff;
                        s += r[0] + r[1] + r[2] < 0.7f * wallSum;
                    }
                    if ((m > 0) != (s > 0)) { ++badRows; }
                    model += m;
                    shadow += s;
                    sumDiff += m > s ? m - s : s - m;
                }
                const bool ok = model > 1500 && badRows <= 4 && sumDiff * 100 <= model * 20;
                YR_LOG("[animmodel] frame %u: model px %u, shadow px %u, rows on/off differing %u, |row count diff| sum %u (%.1f%%)%s\n", frame, model, shadow,
                       badRows, sumDiff, model ? 100.0 * sumDiff / model : 0.0, ok ? "" : " WRONG");
                return ok;
            }

            bool boundsOnly = false;
            Array<RenderItem3D<>*> moverItems;
            bool rt = false, skipped = false, bad = false, wallAdded = false;
            PassGraph* node = nullptr;
            LitPipeline lit;
            Skinning skinning;   // Animator 보다 먼저 선언(늦게 사라짐 — Animator 소멸이 일감을 지움)
            SceneAccelBuilder accel;
            Scene3D<> scene;
            View3D view;
            Transform3D<> camT, sunT, wallT;
            SceneLight<> sun;
            UniquePtr<StageSceneContext> stageContext;
            Sample cesium, fox;
            const GltfImportedClip* run = nullptr;
            Mesh wallMesh;
            LitMaterial wallMaterial;
            RenderItem3D<> wall;
        };
    }

    GpuTestBlock* createAnimModelBlock() { return new AnimModelBlock; }
}
