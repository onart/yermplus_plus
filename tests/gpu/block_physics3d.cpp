// physics3d 블록(spec-59 PJ2): 3D 물리 맥락의 디버그 그리기(DebugDraw3D)를 두 절반에 그려 바이트까지 같은지(차 0) 봅니다.
//   오른쪽: 장 파일(Transform + RigidBody3D + 모양 다섯 — 구·상자·캡슐·원기둥·볼록 껍질, 자식 모양 둘의 컴파운드 몸 하나, 몸 없는 바닥,
//           몸 없는 높이장 둔덕(PJ3 — 메시 콜라이더는 CPU 사본 팩이 있어야 해 unit/physics3d 에서만 봄))을
//           PhysicsWorld3D 의 부품으로 놓음.
//   왼쪽: 같은 장면을 Jolt 직접 길(yr_physics_world3d_jolt.h — 다른 PhysicsWorld3D 의 PhysicsSystem 과 objectLayer)로 손으로 지음. flush 가
//         하는 일(모양을 놓인 차례로 — 몸 없는 모양은 그 자리에서 자기 정적 몸, 그다음 모양이 붙은 몸을 처음 붙은 차례로, 모양 하나·제자리면
//         잎 모양 그대로, 여럿이면 StaticCompoundShape, 재질은 부품 기본 — Jolt 몸 마찰·반발에 같은 값)을 같은 식으로 따라 해서 Jolt 안의
//         몸 번호·층·값이 같아야 시뮬레이션이 같습니다. 회전은 단위만 써서(시작 각속도로 돌게 함) 우리 쪽 자세 셈과 손 길이 비트까지 같게 둡니다.
//   둘 다 PhysicsWorld3D::step() 을 같은 횟수(STEPS, 60 Hz) 부르고(직접 만든 몸·모양은 사용자 값이 없어 동기화·이벤트가 건너뜀), 디버그 그리기
//   (면·경계 상자·접촉 다양체)를 각 절반의 Scene3D 에 둡니다. 스텝은 setup 에서 끝나고 스텝 작업은 멈춰 두어 프레임 dt 와 무관합니다.
// 검사: 두 절반의 모든 바이트가 같음, 그려진 픽셀이 넉넉함, 장 칸 오류 0, 두 월드의 Jolt 몸 수가 같고 만들기 실패 0, 그린 선·삼각형 수가 같음.
#if defined(YR_PHYSICS3D)   // YERM_PHYSICS3D 를 끄면 블록이 없음
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_stage_scene.h"
#include "../../src/scene/yr_debug_draw3d.h"
#include "../../src/scene/yr_lit.h"
#include "../../src/scene/yr_lit_asset.h"
#include "../../src/physics/yr_physics_world3d_jolt.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_string.h"
#include "../../src/core/yr_algorithm.h"

namespace yr {
    namespace {
        constexpr int STEPS = 150;
        const uint8_t CLEAR[4] = { 24, 28, 36, 255 };

        const char* const STAGE_TEXT = R"({ "stage": 1, "nodes": [
  { "key": "ground", "parts": [ { "type": "Transform", "position": [0, -0.5, 0] }, { "type": "BoxCollider3D", "size": [12, 1, 6] } ] },
  { "key": "hill", "parts": [ { "type": "Transform", "position": [2, 0, -2.5] },
      { "type": "HeightFieldCollider3D", "scale": [0.5, 1, 0.5], "heights": [HILL] } ] },
  { "key": "ball", "parts": [ { "type": "Transform", "position": [-2, 4, 0] }, { "type": "RigidBody3D", "angularVelocity": [0, 0, 2] },
      { "type": "SphereCollider3D", "radius": 0.5, "restitution": 0.3 } ] },
  { "key": "crate", "parts": [ { "type": "Transform", "position": [0, 5, 0.5] },
      { "type": "RigidBody3D", "linearVelocity": [0.5, 0, 0], "angularVelocity": [1, 0.5, 0] }, { "type": "BoxCollider3D", "size": [1, 0.6, 0.8] } ] },
  { "key": "pill", "parts": [ { "type": "Transform", "position": [2, 4, -0.5] }, { "type": "RigidBody3D", "angularVelocity": [0, 0, -1] },
      { "type": "CapsuleCollider3D", "halfHeight": 0.4, "radius": 0.3 } ] },
  { "key": "drum", "parts": [ { "type": "Transform", "position": [-1, 7, 0.3] }, { "type": "RigidBody3D" },
      { "type": "CylinderCollider3D", "halfHeight": 0.3, "radius": 0.4 } ] },
  { "key": "gem", "parts": [ { "type": "Transform", "position": [1, 8, 0] }, { "type": "RigidBody3D", "angularVelocity": [0.3, 1, 0] },
      { "type": "ConvexHullCollider3D", "points": [[0, 0.6, 0], [0, -0.6, 0], [0.5, 0, 0], [-0.5, 0, 0], [0, 0, 0.4], [0, 0, -0.4]] } ] },
  { "key": "cart", "parts": [ { "type": "Transform", "position": [0, 10, 0] }, { "type": "RigidBody3D", "angularVelocity": [0, 0, 0.5] } ], "children": [
      { "key": "a", "parts": [ { "type": "Transform", "position": [-0.6, 0, 0] }, { "type": "BoxCollider3D", "size": [0.6, 0.6, 0.6] } ] },
      { "key": "b", "parts": [ { "type": "Transform", "position": [0.6, 0, 0] }, { "type": "SphereCollider3D", "radius": 0.35 } ] } ] }
] })";

        /// 지은 모양(참조를 쥠 — 설정·결과가 사라져도 남음). 실패면 빈 Ref.
        constexpr uint32_t HILL_N = 9;
        /// 둔덕 표본(장 글의 HILL 과 같은 값 — 가운데 높고 가장자리 0).
        float hillAt(uint32_t x, uint32_t z) {
            const float dx = float(x) - 4.0f, dz = float(z) - 4.0f;
            const float d = 1.0f - (dx * dx + dz * dz) / 32.0f;
            return d > 0.0f ? float(int(d * 1000.0f + 0.5f)) / 1000.0f : 0.0f;
        }

        JPH::RefConst<JPH::Shape> made(const JPH::ShapeSettings::ShapeResult& r) { return r.HasError() ? JPH::RefConst<JPH::Shape>() : r.Get(); }

        class Physics3DBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~Physics3DBlock() override {
                if (target) { target->setRecorder(nullptr); }
                if (codeNode) { codeView.removeTarget(codeNode.get()); }
                if (stageNode) { stageView.removeTarget(stageNode.get()); }
                stage.unload();
                codeWorld.setDebugDraw(nullptr, 0);
                stageWorld.setDebugDraw(nullptr, 0);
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
                if (W < 64 || H < 64 || (W & 3u) || (H & 1u)) { YR_LOG("[physics3d] size must be at least 64x64, width a multiple of 4, height even\n"); return false; }
                half = W / 2;
                if (!codeDraw.create() || !stageDraw.create()) { YR_LOG("[physics3d] DebugDraw3D::create (%u)\n", unsigned(Graphics::lastResult())); return false; }
                if (!codeDraw.addTo(&codeScene) || !stageDraw.addTo(&stageScene)) { YR_LOG("[physics3d] DebugDraw3D::addTo\n"); return false; }
                codeWorld.setRunning(false);
                stageWorld.setRunning(false);
                if (!buildCode() || !buildStage()) { return false; }
                const uint32_t flags = PhysicsWorld3D::DRAW_SHAPES | PhysicsWorld3D::DRAW_BOUNDS | PhysicsWorld3D::DRAW_CONTACTS;
                codeWorld.setDebugDraw(&codeDraw, flags);
                stageWorld.setDebugDraw(&stageDraw, flags);
                for (int i = 0; i < STEPS; ++i) {
                    codeWorld.step();
                    stageWorld.step();
                }

                Transform3D<>* cams[2] = { &codeCam, &stageCam };
                View3D* views[2] = { &codeView, &stageView };
                Scene3D<>* scenes[2] = { &codeScene, &stageScene };
                DebugDraw3D* draws[2] = { &codeDraw, &stageDraw };
                UniquePtr<PassGraph>* nodes[2] = { &codeNode, &stageNode };
                Texture results[2];
                for (int i = 0; i < 2; ++i) {
                    cams[i]->setLocalPosition(vec3(0, 3.5f, -11));
                    cams[i]->setLocalRotation(quat::rotation(vec3(1, 0, 0), 0.2f));
                    views[i]->addScene(scenes[i]);
                    views[i]->camera.attachTo(cams[i]);
                    views[i]->setPerspective(0.8f, 0.1f, 50.0f);
                    RenderPassCreationOptions fo;
                    fo.width = half;
                    fo.height = H;
                    fo.color[0].format = TextureFormat::RGBA8_UNORM;
                    fo.color[0].sampledAfter = true;
                    for (int c = 0; c < 4; ++c) { fo.color[0].clear[c] = float(CLEAR[c]) / 255.0f; }
                    fo.depth.format = TextureFormat::D32_FLOAT;
                    RenderPass fp = Graphics::createRenderPass(fo);
                    if (!fp) { YR_LOG("[physics3d] pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                    *nodes[i] = makeUnique<PassGraph>(fp);
                    if (!views[i]->addTarget(nodes[i]->get(), 0, &draws[i]->pass(), 1)) { YR_LOG("[physics3d] addTarget\n"); return false; }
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
                if (!blitSet) { YR_LOG("[physics3d] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                node.setRecorder(this);
                node.setPredecessor(0, codeNode.get());
                node.setPredecessor(1, stageNode.get());

                const PhysicsWorld3D::Stats cs = codeWorld.stats(), st = stageWorld.stats();
                // Jolt 몸 8(동적 6 + 몸 없는 바닥·둔덕의 정적 2), 부품 쪽 몸 6·모양 9
                countsOk = cs.worldBodies == st.worldBodies && st.worldBodies == 8 && st.bodies == 6 && st.shapes == 9 && st.failures == 0 &&
                           st.pending == 0 && cs.failures == 0 && codeDraw.lineCount() == stageDraw.lineCount() &&
                           codeDraw.triangleCount() == stageDraw.triangleCount() && stageDraw.triangleCount() > 0;
                YR_LOG("[physics3d] %d steps: jolt bodies %u/%u, stage bodies %u shapes %u failures %u, lines %u/%u triangles %u/%u, active %u/%u\n",
                       STEPS, cs.worldBodies, st.worldBodies, st.bodies, st.shapes, st.failures, codeDraw.lineCount(), stageDraw.lineCount(),
                       codeDraw.triangleCount(), stageDraw.triangleCount(), systemOf(codeWorld)->GetNumActiveBodies(JPH::EBodyType::RigidBody),
                       systemOf(stageWorld)->GetNumActiveBodies(JPH::EBodyType::RigidBody));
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
                    YR_LOG("[physics3d] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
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
                        drawn += (a[0] != CLEAR[0] || a[1] != CLEAR[1] || a[2] != CLEAR[2]) ? 1u : 0u;
                    }
                }
                const uint32_t total = half * H;
                const auto ball = stage.find(StageKey("ball")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
                const cmat4 m = ball ? ball->transform->getGlobalTransform() : cmat4();
                YR_LOG("[physics3d] frame %u: differing pixels %u of %u (first %u,%u, max byte diff %d), drawn %u, stage failures %u, ball (%.4f, %.4f, %.4f)\n",
                       frame, diff, total, firstX, firstY, worst, drawn, stage.failures(), m._14, m._24, m._34);
                return diff == 0 && drawn > total / 20 && stageOk && countsOk;
            }

        private:
            /// RigidBody3D·재질 기본과 같은 동적 몸(모양 마찰은 Jolt 몸 값으로 — 사용자 값 없는 모양은 섞기 함수가 몸 값을 씀).
            bool dynamicBody(const JPH::RefConst<JPH::Shape>& shape, const vec3& at, const vec3& velocity, const vec3& angular, float restitution) {
                if (!shape) { return false; }
                JPH::BodyCreationSettings s(shape, JPH::RVec3(at.x, at.y, at.z), JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, JPH::ObjectLayer(moving));
                const RigidBody3D body;
                const Collider3DMaterial m;
                s.mLinearVelocity = toJolt(velocity);
                s.mAngularVelocity = toJolt(angular);
                s.mLinearDamping = body.linearDamping;
                s.mAngularDamping = body.angularDamping;
                s.mGravityFactor = body.gravityScale;
                s.mFriction = m.friction;
                s.mRestitution = restitution;
                return !systemOf(codeWorld)->GetBodyInterfaceNoLock().CreateAndAddBody(s, JPH::EActivation::Activate).IsInvalid();
            }

            /// 오른쪽 장과 같은 장면을 Jolt 직접 길로(flush 와 같은 차례: 몸 없는 바닥 → 몸들을 첫 모양 차례로).
            bool buildCode() {
                const Collider3DMaterial m;
                const uint32_t still = codeWorld.objectLayer(m.category, m.mask, true);
                moving = codeWorld.objectLayer(m.category, m.mask, false);
                JPH::BodyInterface& bi = systemOf(codeWorld)->GetBodyInterfaceNoLock();
                bool ok = still == 0 && moving == 1;
                {
                    const JPH::RefConst<JPH::Shape> g = made(JPH::BoxShapeSettings(JPH::Vec3(6, 0.5f, 3), 0.05f).Create());
                    JPH::BodyCreationSettings s(g, JPH::RVec3(0, -0.5f, 0), JPH::Quat::sIdentity(), JPH::EMotionType::Static, JPH::ObjectLayer(still));
                    s.mFriction = m.friction;
                    s.mRestitution = m.restitution;
                    ok = ok && g != nullptr && !bi.CreateAndAddBody(s, JPH::EActivation::DontActivate).IsInvalid();
                }
                {
                    float samples[HILL_N * HILL_N];
                    for (uint32_t z = 0; z < HILL_N; ++z) {
                        for (uint32_t x = 0; x < HILL_N; ++x) { samples[z * HILL_N + x] = hillAt(x, z); }
                    }
                    const JPH::RefConst<JPH::Shape> h = made(JPH::HeightFieldShapeSettings(samples, JPH::Vec3(0, 0, 0), JPH::Vec3(0.5f, 1, 0.5f), HILL_N).Create());
                    JPH::BodyCreationSettings s(h, JPH::RVec3(2, 0, -2.5f), JPH::Quat::sIdentity(), JPH::EMotionType::Static, JPH::ObjectLayer(still));
                    s.mFriction = m.friction;
                    s.mRestitution = m.restitution;
                    ok = ok && h != nullptr && !bi.CreateAndAddBody(s, JPH::EActivation::DontActivate).IsInvalid();
                }
                ok = ok && dynamicBody(made(JPH::SphereShapeSettings(0.5f).Create()), vec3(-2, 4, 0), vec3(0, 0, 0), vec3(0, 0, 2), 0.3f);
                ok = ok && dynamicBody(made(JPH::BoxShapeSettings(JPH::Vec3(0.5f, 0.3f, 0.4f), 0.05f).Create()), vec3(0, 5, 0.5f), vec3(0.5f, 0, 0),
                                       vec3(1, 0.5f, 0), 0.0f);
                ok = ok && dynamicBody(made(JPH::CapsuleShapeSettings(0.4f, 0.3f).Create()), vec3(2, 4, -0.5f), vec3(0, 0, 0), vec3(0, 0, -1), 0.0f);
                ok = ok && dynamicBody(made(JPH::CylinderShapeSettings(0.3f, 0.4f, 0.05f).Create()), vec3(-1, 7, 0.3f), vec3(0, 0, 0), vec3(0, 0, 0), 0.0f);
                {
                    JPH::Array<JPH::Vec3> pts = { JPH::Vec3(0, 0.6f, 0), JPH::Vec3(0, -0.6f, 0), JPH::Vec3(0.5f, 0, 0), JPH::Vec3(-0.5f, 0, 0),
                                                  JPH::Vec3(0, 0, 0.4f), JPH::Vec3(0, 0, -0.4f) };
                    ok = ok && dynamicBody(made(JPH::ConvexHullShapeSettings(pts).Create()), vec3(1, 8, 0), vec3(0, 0, 0), vec3(0.3f, 1, 0), 0.0f);
                }
                {
                    JPH::StaticCompoundShapeSettings cs;
                    const JPH::RefConst<JPH::Shape> a = made(JPH::BoxShapeSettings(JPH::Vec3(0.3f, 0.3f, 0.3f), 0.05f).Create());
                    const JPH::RefConst<JPH::Shape> b = made(JPH::SphereShapeSettings(0.35f).Create());
                    ok = ok && a != nullptr && b != nullptr;
                    if (ok) {
                        cs.AddShape(JPH::Vec3(-0.6f, 0, 0), JPH::Quat::sIdentity(), a, 0);
                        cs.AddShape(JPH::Vec3(0.6f, 0, 0), JPH::Quat::sIdentity(), b, 1);
                        ok = dynamicBody(made(cs.Create()), vec3(0, 10, 0), vec3(0, 0, 0), vec3(0, 0, 0.5f), 0.0f);
                    }
                }
                if (!ok) { YR_LOG("[physics3d] code scene\n"); }
                return ok;
            }

            bool buildStage() {
                if (!context.registerParts<LitMaterial>(registry) || !stageWorld.registerParts(registry)) { YR_LOG("[physics3d] registerParts\n"); return false; }
                // 장 글의 HILL 자리에 둔덕 표본을 넣음(손 절반과 같은 값, 소수 셋째 자리 — 글로 쓰고 읽어도 같은 float)
                String text = STAGE_TEXT;
                {
                    String hill;
                    char num[16];
                    for (uint32_t i = 0; i < HILL_N * HILL_N; ++i) {
                        std::snprintf(num, sizeof num, i ? ", %.3f" : "%.3f", double(hillAt(i % HILL_N, i / HILL_N)));
                        hill += num;
                    }
                    const char* at = std::strstr(text.data(), "HILL");
                    String full;
                    full.append(text.data(), size_t(at - text.data()));
                    full += hill;
                    full += at + 4;
                    text = std::move(full);
                }
                StageRecord record;
                uint32_t line = 0;
                const StageRecord::Result res = StageRecord::parse(text.data(), text.size(), &record, &line);
                if (res != StageRecord::Result::OK) { YR_LOG("[physics3d] parse %u line %u\n", unsigned(res), line); return false; }
                if (!stage.place(record, registry)) { YR_LOG("[physics3d] place reason %u\n", unsigned(stage.lastReason())); return false; }
                stageOk = stage.failures() == 0;
                if (!stageOk) { YR_LOG("[physics3d] stage failures %u reason %u\n", stage.failures(), unsigned(stage.lastReason())); }
                stageWorld.flush();
                return true;
            }

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, half = 0;
            uint32_t moving = 0;
            // 소멸 순서: stage(엔티티) → 맥락·등록표 → 월드 → 디버그 그리기(씬에서 뺌) → 보기 → 씬
            Scene3D<> codeScene, stageScene;
            View3D codeView, stageView;
            Transform3D<> codeCam, stageCam;
            DebugDraw3D codeDraw, stageDraw;
            PhysicsWorld3D codeWorld, stageWorld;
            StageRegistry registry;
            StageSceneContext context{ nullptr };
            Stage stage;
            bool stageOk = false, countsOk = false;
            UniquePtr<PassGraph> codeNode, stageNode;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;
        };
    }

    GpuTestBlock* createPhysics3DBlock() { return new Physics3DBlock(); }
}
#endif // YR_PHYSICS3D
