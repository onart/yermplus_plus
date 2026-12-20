// physics2d 블록(spec-52 PH2): 2D 물리 맥락의 디버그 그리기를 두 절반에 그려 바이트까지 같은지(차 0) 봅니다.
//   오른쪽: 장 파일(Transform2D + RigidBody2D + 모양 다섯 — 원·캡슐·상자(기울임)·다각형·체인, 정적 셋·동적 다섯)을 PhysicsWorld2D 의 부품으로 놓음.
//   왼쪽: 같은 장면을 Box2D 직접 길(yr_physics_world2d_box2d.h — 다른 PhysicsWorld2D 의 b2WorldId)로 손으로 지음. 부품의 마무리 훅·flush 가
//         하는 일(몸 먼저 놓인 차례, 그다음 모양 차례 — 몸 없는 모양은 그 자리에서 자기 정적 몸, 상자는 네 모서리의 볼록 껍질, 열린 체인은
//         끝을 늘인 유령 점)을 같은 식으로 따라 해서 Box2D 안의 차례·값이 같아야 시뮬레이션이 같습니다.
//   둘 다 PhysicsWorld2D::step() 을 같은 횟수(STEPS, 60 Hz) 부르고(직접 만든 몸·모양은 userData 가 없어 동기화·이벤트가 건너뜀),
//   디버그 그리기(모양·접촉점)를 각 절반의 Scene2D 에 둡니다. 스텝은 setup 에서 끝나고 맥락의 스텝 작업은 멈춰 두어 프레임 dt 와 무관합니다.
// 검사: 두 절반의 모든 바이트가 같음, 그려진 픽셀이 넉넉함, 장 칸 오류 0, 두 월드의 몸·모양 수가 같고 만들기 실패 0.
#if defined(YR_PHYSICS2D)   // YERM_PHYSICS2D 를 끄면 블록이 없음
#include "yr_gputest.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/scene/yr_stage_scene2d.h"
#include "../../src/physics/yr_physics_world2d_box2d.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_blit_frag_yrsh.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_algorithm.h"

namespace yr {
    namespace {
        constexpr int STEPS = 150;

        const char* const STAGE_TEXT = R"({ "stage": 1, "nodes": [
  { "key": "ground", "parts": [ { "type": "Transform2D", "position": [160, 340] }, { "type": "BoxCollider2D", "size": [300, 20] } ] },
  { "key": "ramp", "parts": [ { "type": "Transform2D", "position": [70, 220] },
      { "type": "PolygonCollider2D", "points": [[-60, -30], [60, 30], [-60, 30]] } ] },
  { "key": "rail", "parts": [ { "type": "ChainCollider2D", "points": [[180, 260], [230, 285], [290, 255], [310, 200]] } ] },
  { "key": "ball", "parts": [ { "type": "Transform2D", "position": [40, 40] }, { "type": "RigidBody2D", "angularVelocity": 2 },
      { "type": "CircleCollider2D", "radius": 12, "restitution": 0.3 } ] },
  { "key": "crate", "parts": [ { "type": "Transform2D", "position": [100, 20] }, { "type": "RigidBody2D", "linearVelocity": [20, 0] },
      { "type": "BoxCollider2D", "size": [26, 18], "angle": 0.4 } ] },
  { "key": "pill", "parts": [ { "type": "Transform2D", "position": [230, 30] }, { "type": "RigidBody2D" },
      { "type": "CapsuleCollider2D", "center1": [-10, 0], "center2": [10, 0], "radius": 7 } ] },
  { "key": "gem", "parts": [ { "type": "Transform2D", "position": [270, 90] }, { "type": "RigidBody2D", "angularVelocity": -1 },
      { "type": "PolygonCollider2D", "points": [[0, -12], [11, -4], [7, 10], [-7, 10], [-11, -4]], "radius": 2 } ] },
  { "key": "drop", "parts": [ { "type": "Transform2D", "position": [160, 0] }, { "type": "RigidBody2D", "bullet": true },
      { "type": "CircleCollider2D", "radius": 6, "restitution": 0.6, "friction": 0.2 } ] }
] })";

        /// 부품 기본(Collider2DMaterial)과 같은 모양 정의.
        b2ShapeDef shapeDef(float friction, float restitution) {
            b2ShapeDef def = b2DefaultShapeDef();
            const Collider2DMaterial m;
            b2SurfaceMaterial surface = b2DefaultSurfaceMaterial();
            surface.friction = friction;
            surface.restitution = restitution;
            b2Filter filter = b2DefaultFilter();
            filter.categoryBits = m.category;
            filter.maskBits = m.mask;
            def.material = surface;
            def.density = m.density;
            def.filter = filter;
            def.isSensor = m.sensor;
            def.enableSensorEvents = m.sensorEvents;
            def.enableContactEvents = m.contactEvents;
            def.enableHitEvents = m.hitEvents;
            return def;
        }

        /// RigidBody2D 기본과 같은 동적 몸.
        b2BodyId dynamicBody(b2WorldId world, const vec2& at, const vec2& velocity, float angular, bool bullet) {
            b2BodyDef d = b2DefaultBodyDef();
            d.type = b2_dynamicBody;
            d.position = b2Vec2{ at.x, at.y };
            d.rotation = b2Rot{ 1.0f, 0.0f };
            d.linearVelocity = b2Vec2{ velocity.x, velocity.y };
            d.angularVelocity = angular;
            d.isBullet = bullet;
            return b2CreateBody(world, &d);
        }

        /// 몸 없는 모양의 자기 정적 몸.
        b2BodyId staticBody(b2WorldId world, const vec2& at) {
            b2BodyDef d = b2DefaultBodyDef();
            d.type = b2_staticBody;
            d.position = b2Vec2{ at.x, at.y };
            d.rotation = b2Rot{ 1.0f, 0.0f };
            return b2CreateBody(world, &d);
        }

        bool polygonShape(b2BodyId body, const vec2* points, int count, float radius, float friction, float restitution) {
            b2Vec2 p[B2_MAX_POLYGON_VERTICES];
            for (int i = 0; i < count; ++i) { p[i] = b2Vec2{ points[i].x, points[i].y }; }
            const b2Hull hull = b2ComputeHull(p, count);
            if (hull.count == 0) { return false; }
            const b2Polygon poly = b2MakePolygon(&hull, radius);
            const b2ShapeDef def = shapeDef(friction, restitution);
            return b2Shape_IsValid(b2CreatePolygonShape(body, &def, &poly));
        }

        /// BoxCollider2D 와 같이 네 모서리(가운데 + 돌린 반 크기)의 볼록 껍질.
        bool boxShape(b2BodyId body, const vec2& size, float angle, float friction, float restitution) {
            const complex q = complex::rotation(angle);
            const vec2 h = size * 0.5f;
            const vec2 corners[4] = { vec2(-h.x, -h.y), vec2(h.x, -h.y), vec2(h.x, h.y), vec2(-h.x, h.y) };
            vec2 p[4];
            for (int i = 0; i < 4; ++i) { p[i] = vec2(0, 0) + q.rotate(corners[i]); }
            return polygonShape(body, p, 4, 0.0f, friction, restitution);
        }

        bool circleShape(b2BodyId body, float radius, float friction, float restitution) {
            const b2Circle c{ b2Vec2{ 0, 0 }, radius };
            const b2ShapeDef def = shapeDef(friction, restitution);
            return b2Shape_IsValid(b2CreateCircleShape(body, &def, &c));
        }

        class Physics2DBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~Physics2DBlock() override {
                if (target) { target->setRecorder(nullptr); }
                if (codeNode) { codeView.removeTarget(codeNode.get()); }
                if (stageNode) { stageView.removeTarget(stageNode.get()); }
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
                if (W < 64 || H < 64 || (W & 3u) || (H & 1u)) { YR_LOG("[physics2d] size must be at least 64x64, width a multiple of 4, height even\n"); return false; }
                half = W / 2;
                if (!pipe.create()) { YR_LOG("[physics2d] SpritePipeline::create (%u)\n", unsigned(Graphics::lastResult())); return false; }
                codeWorld.setRunning(false);
                stageWorld.setRunning(false);
                const uint32_t flags = PhysicsWorld2D::DRAW_SHAPES | PhysicsWorld2D::DRAW_CONTACTS;
                if (!codeWorld.setDebugDraw(&codeScene, &pipe, flags) || !stageWorld.setDebugDraw(&stageScene, &pipe, flags)) {
                    YR_LOG("[physics2d] setDebugDraw\n");
                    return false;
                }
                if (!buildCode() || !buildStage()) { return false; }
                for (int i = 0; i < STEPS; ++i) {
                    codeWorld.step();
                    stageWorld.step();
                }
                codeView.addScene(&codeScene);
                stageView.addScene(&stageScene);

                UniquePtr<PassGraph>* nodes[2] = { &codeNode, &stageNode };
                View2D* views[2] = { &codeView, &stageView };
                Texture results[2];
                for (int i = 0; i < 2; ++i) {
                    RenderPassCreationOptions fo;
                    fo.width = half;
                    fo.height = H;
                    fo.color[0].format = TextureFormat::RGBA8_UNORM;
                    fo.color[0].sampledAfter = true;
                    fo.color[0].clear[0] = 24.0f / 255.0f; fo.color[0].clear[1] = 28.0f / 255.0f; fo.color[0].clear[2] = 36.0f / 255.0f; fo.color[0].clear[3] = 1.0f;
                    RenderPass fp = Graphics::createRenderPass(fo);
                    if (!fp) { YR_LOG("[physics2d] pass (%u)\n", unsigned(Graphics::lastResult())); return false; }
                    *nodes[i] = makeUnique<PassGraph>(fp);
                    if (!views[i]->addTarget(nodes[i]->get(), 0, &pipe.pass(), 1)) { YR_LOG("[physics2d] addTarget\n"); return false; }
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
                if (!blitSet) { YR_LOG("[physics2d] blit (%u)\n", unsigned(Graphics::lastResult())); return false; }
                node.setRecorder(this);
                node.setPredecessor(0, codeNode.get());
                node.setPredecessor(1, stageNode.get());

                const b2Counters cc = b2World_GetCounters(worldIdOf(codeWorld)), sc = b2World_GetCounters(worldIdOf(stageWorld));
                const PhysicsWorld2D::Stats st = stageWorld.stats();
                // b2 몸 8(동적 5 + 몸 없는 모양의 정적 3), b2 모양은 체인 조각을 따로 셈. 부품 쪽 모양 수는 부품(8)
                countsOk = cc.bodyCount == sc.bodyCount && cc.shapeCount == sc.shapeCount && cc.bodyCount == 8 && st.bodies == 5 && st.shapes == 8 &&
                           st.failures == 0 && st.pending == 0 && codeWorld.stats().failures == 0;
                YR_LOG("[physics2d] %d steps: b2 bodies %d/%d shapes %d/%d contacts %d/%d, stage bodies %u shapes %u failures %u\n", STEPS,
                       cc.bodyCount, sc.bodyCount, cc.shapeCount, sc.shapeCount, cc.contactCount, sc.contactCount, st.bodies, st.shapes, st.failures);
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
                    YR_LOG("[physics2d] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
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
                        drawn += (a[0] != 24 || a[1] != 28 || a[2] != 36) ? 1u : 0u;
                    }
                }
                const uint32_t total = half * H;
                const Transform2D<>* ball = stageTransform("ball");
                const cmat3 m = ball ? ball->getGlobalTransform() : cmat3();
                YR_LOG("[physics2d] frame %u: differing pixels %u of %u (first %u,%u, max byte diff %d), drawn %u, stage failures %u, ball (%.3f, %.3f)\n",
                       frame, diff, total, firstX, firstY, worst, drawn, stage.failures(), m._13, m._23);
                return diff == 0 && drawn > total / 20 && stageOk && countsOk;
            }

        private:
            /// 오른쪽 장과 같은 장면을 Box2D 직접 길로(flush 와 같은 차례: 동적 몸 다섯 → 모양 차례대로, 몸 없는 모양은 자기 정적 몸).
            bool buildCode() {
                const b2WorldId world = worldIdOf(codeWorld);
                const b2BodyId ball = dynamicBody(world, vec2(40, 40), vec2(0, 0), 2.0f, false);
                const b2BodyId crate = dynamicBody(world, vec2(100, 20), vec2(20, 0), 0.0f, false);
                const b2BodyId pill = dynamicBody(world, vec2(230, 30), vec2(0, 0), 0.0f, false);
                const b2BodyId gem = dynamicBody(world, vec2(270, 90), vec2(0, 0), -1.0f, false);
                const b2BodyId drop = dynamicBody(world, vec2(160, 0), vec2(0, 0), 0.0f, true);
                bool ok = boxShape(staticBody(world, vec2(160, 340)), vec2(300, 20), 0.0f, 0.6f, 0.0f);
                const vec2 ramp[3] = { vec2(-60, -30), vec2(60, 30), vec2(-60, 30) };
                ok = ok && polygonShape(staticBody(world, vec2(70, 220)), ramp, 3, 0.0f, 0.6f, 0.0f);
                {
                    const b2Vec2 p[4] = { { 180, 260 }, { 230, 285 }, { 290, 255 }, { 310, 200 } };
                    const b2SurfaceMaterial surface = shapeDef(0.6f, 0.0f).material;
                    const b2ShapeDef sd = shapeDef(0.6f, 0.0f);
                    b2ChainDef cd = b2DefaultChainDef();
                    cd.points = p;
                    cd.pointCount = 4;
                    cd.isLoop = false;
                    cd.materials = &surface;
                    cd.materialCount = 1;
                    cd.filter = sd.filter;
                    cd.enableSensorEvents = sd.enableSensorEvents;
                    cd.ghost1 = b2Sub(p[0], b2Sub(p[1], p[0]));
                    cd.ghost2 = b2Add(p[3], b2Sub(p[3], p[2]));
                    ok = ok && b2Chain_IsValid(b2CreateChain(staticBody(world, vec2(0, 0)), &cd));
                }
                ok = ok && circleShape(ball, 12.0f, 0.6f, 0.3f);
                ok = ok && boxShape(crate, vec2(26, 18), 0.4f, 0.6f, 0.0f);
                {
                    const b2Capsule c{ b2Vec2{ -10, 0 }, b2Vec2{ 10, 0 }, 7.0f };
                    const b2ShapeDef def = shapeDef(0.6f, 0.0f);
                    ok = ok && b2Shape_IsValid(b2CreateCapsuleShape(pill, &def, &c));
                }
                const vec2 gemPoints[5] = { vec2(0, -12), vec2(11, -4), vec2(7, 10), vec2(-7, 10), vec2(-11, -4) };
                ok = ok && polygonShape(gem, gemPoints, 5, 2.0f, 0.6f, 0.0f);
                ok = ok && circleShape(drop, 6.0f, 0.2f, 0.6f);
                if (!ok) { YR_LOG("[physics2d] code scene\n"); }
                return ok;
            }

            bool buildStage() {
                if (!context.registerParts(registry) || !stageWorld.registerParts(registry)) { YR_LOG("[physics2d] registerParts\n"); return false; }
                StageRecord record;
                uint32_t line = 0;
                const StageRecord::Result res = StageRecord::parse(STAGE_TEXT, std::strlen(STAGE_TEXT), &record, &line);
                if (res != StageRecord::Result::OK) { YR_LOG("[physics2d] parse %u line %u\n", unsigned(res), line); return false; }
                if (!stage.place(record, registry)) { YR_LOG("[physics2d] place reason %u\n", unsigned(stage.lastReason())); return false; }
                stageOk = stage.failures() == 0;
                if (!stageOk) { YR_LOG("[physics2d] stage failures %u reason %u\n", stage.failures(), unsigned(stage.lastReason())); }
                return true;
            }

            const Transform2D<>* stageTransform(const char* key) const {
                const auto t = stage.find(StageKey(key)).getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
                return t ? t->transform : nullptr;
            }

            PassGraph* target = nullptr;
            uint32_t W = 0, H = 0, half = 0;
            SpritePipeline pipe;
            // 소멸 순서: stage(엔티티) → 월드(디버그 그리기 항목을 씬에서 뺌) → 씬
            Scene2D<> codeScene, stageScene;
            View2D codeView, stageView;
            PhysicsWorld2D codeWorld, stageWorld;
            StageRegistry registry;
            StageScene2DContext context{ nullptr, nullptr };
            Stage stage;
            bool stageOk = false, countsOk = false;
            UniquePtr<PassGraph> codeNode, stageNode;
            ShaderModule blitVs, blitFs;
            Pipeline blit;
            ShaderResourceSet blitSet;
        };
    }

    GpuTestBlock* createPhysics2DBlock() { return new Physics2DBlock(); }
}
#endif // YR_PHYSICS2D
