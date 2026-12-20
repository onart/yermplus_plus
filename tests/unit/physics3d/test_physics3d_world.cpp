// 3D 물리 맥락(spec-59 PJ2) CPU 단위 시험 — test_physics3d.cpp(Jolt 날 시험)의 main 이 부릅니다.
//   맥락 값(기본·거절), 놓기·떨어져 내려앉기·이벤트(접촉 시작·hit, 두 보기), 동기화 셋(동적 물리 → Transform·돌리고 키운 부모 밑 동적,
//   키네마틱 Transform → 목표, 정적 옮김), 모양 다섯(구·상자·캡슐·원기둥·볼록 껍질)과 노드 스케일·모양 회전, 컴파운드(조상 몸 하나에
//   자식 모양 둘 → StaticCompoundShape, 장 내림 뒤 몸 지움), 걸러내기(몸 단위 mask·컴파운드 안 모양 단위), 센서(들어옴·나감, 막지 않음),
//   지운 모양의 이벤트 무효, 질의(레이·모든 레이·걸러내기·겹침·점·경계·모양 던지기·잘못된 질의 모양), 표면 속도(컨베이어 부호·돌린 띠),
//   칸 오류, 같은 입력 두 번 자세·이벤트 해시, 스텝 작업(Updator)·tick 비움·편집 표식, 디버그 그리기(가짜 DebugDraw3D 로 선·삼각형 수).
// GPU 가 없으므로 그래픽스 앞면은 tests/unit/stage 의 가짜(fake_gfx)와 이 폴더의 fake_draw3d 를 씁니다.

#include "../../../src/physics/yr_physics_world3d_jolt.h"
#include "../../../src/scene/yr_stage_scene.h"
#include "../../../src/scene/yr_debug_draw3d.h"
#include "../../../src/core/yr_update.h"

#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace yr;

namespace yr {
    extern int g_fake3dCommits;
}

/// 3D 맥락 등록에 넘길 머티리얼 형식(이 시험은 RenderItem 을 쓰지 않음 — GPU 없이 만들어지는 Material).
struct TestMaterial : Material {};
namespace yr {
    template<> struct AssetLoader<TestMaterial> {
        static constexpr AssetType TYPE = AssetType::MATERIAL;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = String;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&&, Staged*, uint32_t*) { return true; }
        template<bool MT> static bool create(Staged&&, const detail::AssetDepsOf<MT>&, TestMaterial*, uint32_t*) { return true; }
    };
}

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static void reap() {
    for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }
}

static StageRecord parseOk(const char* text) {
    StageRecord r;
    uint32_t line = 0;
    const StageRecord::Result res = StageRecord::parse(text, std::strlen(text), &r, &line);
    CHECK(res == StageRecord::Result::OK);
    if (res != StageRecord::Result::OK) { std::printf("  parse result %u line %u\n", uint32_t(res), line); }
    return r;
}

static Transform3D<>* t3(const Stage& s, const char* key) {
    const auto t = s.find(StageKey(key)).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
    return t ? t->transform : nullptr;
}
static RigidBody3D* body(const Stage& s, const char* key) {
    const auto b = s.find(StageKey(key)).getComponent<RigidBody3D, NEVER, 0, Reap::MarkCompact>();
    return b ? b.operator->() : nullptr;
}
template<class C> static C* collider(const Stage& s, const char* key) {
    const auto c = s.find(StageKey(key)).getComponent<C, NEVER, 0, Reap::MarkCompact>();
    return c ? c.operator->() : nullptr;
}
static vec3 gpos(const Transform3D<>* t) {
    const cmat4 m = t->getGlobalTransform();
    return vec3(m._14, m._24, m._34);
}
static bool near(float a, float b, float tol) { return std::fabs(a - b) <= tol; }
static bool nearV(const vec3& a, const vec3& b, float tol) { return near(a.x, b.x, tol) && near(a.y, b.y, tol) && near(a.z, b.z, tol); }

/// Jolt 몸의 자세.
static vec3 joltPos(const PhysicsWorld3D& w, const RigidBody3D& b) {
    return fromJolt(JPH::Vec3(systemOf(w)->GetBodyInterfaceNoLock().GetPosition(bodyIdOf(b))));
}
static quat joltRot(const PhysicsWorld3D& w, const RigidBody3D& b) { return fromJolt(systemOf(w)->GetBodyInterfaceNoLock().GetRotation(bodyIdOf(b))); }

/// 같은 등록표에 3D 맥락(Transform)과 물리 맥락.
struct Rig {
    StageSceneContext ctx{ nullptr };
    PhysicsWorld3D physics;
    StageRegistry reg;
    Rig() {
        CHECK(ctx.registerParts<TestMaterial>(reg));
        CHECK(physics.registerParts(reg));
        physics.setRunning(false);   // 시험은 step() 을 직접 부름(Updator 길은 testUpdator)
    }
    void steps(int n) {
        for (int i = 0; i < n; ++i) { physics.step(); }
    }
};

#define GROUND R"({ "key": "ground", "parts": [ { "type": "Transform", "position": [0, -0.5, 0] }, { "type": "BoxCollider3D", "size": [40, 1, 40] } ] })"

// ---------------------------------------------------------------- 맥락 값

static void testBasics() {
    PhysicsWorld3D w;
    CHECK(w.gravity().y == -9.81f && w.gravity().x == 0.0f && w.gravity().z == 0.0f);
    CHECK(w.stepPeriod().nanoseconds() == 16'667'000 && w.collisionSteps() == 1 && w.running());
    CHECK(!w.setStepPeriod(Duration::zero()) && !w.setCollisionSteps(0) && !w.setHitEventThreshold(-1.0f) && !w.setHitEventThreshold(NAN));
    CHECK(w.setCollisionSteps(2) && w.collisionSteps() == 2);
    w.setGravity(vec3(0, -5, 0));
    CHECK(systemOf(w) && systemOf(w)->GetGravity().GetY() == -5.0f);
    w.setGravity(vec3(NAN, 0, 0));
    CHECK(w.gravity().y == -5.0f);   // 거절
    const PhysicsWorld3D::Stats s = w.stats();
    CHECK(s.bodies == 0 && s.shapes == 0 && s.worldBodies == 0 && s.pending == 0 && s.steps == 0 && s.failures == 0);
    w.step();
    CHECK(w.stats().steps == 1);
}

// ---------------------------------------------------------------- 떨어져 내려앉기·이벤트

static const char* DROP = R"({ "stage": 1, "nodes": [ )" GROUND R"(,
    { "key": "ball", "parts": [ { "type": "Transform", "position": [0, 2, 0] }, { "type": "RigidBody3D" },
                                { "type": "SphereCollider3D", "radius": 0.5, "hitEvents": true } ] }
] })";

static void testDrop() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(DROP), rig.reg) && s.failures() == 0);
    CHECK(rig.physics.stats().pending == 2 && rig.physics.stats().bodies == 1 && rig.physics.stats().shapes == 2);   // 대기 = 모양 둘
    CHECK(body(s, "ball")->handle() == 0xFFFFFFFFu);   // 다음 스텝 앞(flush)에 만듦
    rig.physics.flush();
    CHECK(rig.physics.stats().pending == 0 && rig.physics.stats().worldBodies == 2);
    JPH::BodyInterface& bi = systemOf(rig.physics)->GetBodyInterfaceNoLock();
    CHECK(bi.GetMotionType(bodyIdOf(*body(s, "ball"))) == JPH::EMotionType::Dynamic);
    const SphereCollider3D* sc = collider<SphereCollider3D>(s, "ball");
    CHECK(shapeOf(*sc) && shapeOf(*sc)->GetSubType() == JPH::EShapeSubType::Sphere);
    CHECK(collider<BoxCollider3D>(s, "ground")->rec->ownBody != 0xFFFFFFFFu);   // 조상 몸 없음 → 자기 정적 몸
    CHECK(bi.GetMotionType(JPH::BodyID(collider<BoxCollider3D>(s, "ground")->rec->ownBody)) == JPH::EMotionType::Static);

    bool begun = false, hit = false;
    const Entity groundNode = s.find(StageKey("ground")), ballNode = s.find(StageKey("ball"));
    for (int i = 0; i < 120; ++i) {
        rig.physics.step();
        for (const PhysicsEvent3D& e : rig.physics.stepEvents()) {
            CHECK(e.step == rig.physics.stats().steps);
            const bool pair = (e.nodeA == groundNode && e.nodeB == ballNode) || (e.nodeA == ballNode && e.nodeB == groundNode);
            if (e.kind == PhysicsEvent3DKind::CONTACT_BEGIN && pair) {
                begun = true;
                CHECK(e.validA && e.validB);
                CHECK((e.nodeA == ballNode ? e.bodyA == ballNode && detail::EntityInternal::isEmpty(e.bodyB)
                                           : e.bodyB == ballNode && detail::EntityInternal::isEmpty(e.bodyA)));   // 바닥은 자기 정적 몸
                CHECK(near(std::fabs(e.normal.y), 1.0f, 1e-3f) && near(e.point.y, 0.0f, 0.1f));
                CHECK(bodyIdOfShape(e.shapeA) != bodyIdOfShape(e.shapeB));
            }
            if (e.kind == PhysicsEvent3DKind::HIT && pair) {
                hit = true;
                CHECK(e.strength > 1.0f);   // 문턱 1 m/s 넘음
            }
        }
    }
    CHECK(begun && hit);
    CHECK(rig.physics.tickEvents().size() >= 2);   // tick 누적(Updator 를 돌리지 않아 비우지 않음)
    rig.physics.clearTickEvents();
    CHECK(rig.physics.tickEvents().empty());
    const Transform3D<>* bt = t3(s, "ball");
    std::printf("  drop: ball rest y %.4f\n", gpos(bt).y);
    CHECK(near(gpos(bt).y, 0.5f, 0.03f) && near(gpos(bt).x, 0.0f, 1e-3f));
    CHECK(nearV(joltPos(rig.physics, *body(s, "ball")), gpos(bt), 1e-4f));
    CHECK(rig.physics.stats().steps == 120 && rig.physics.stats().failures == 0);
}

// ---------------------------------------------------------------- 동기화 셋

static const char* SYNC = R"({ "stage": 1, "nodes": [
    { "key": "lift", "parts": [ { "type": "Transform", "position": [0, 1, 0] }, { "type": "RigidBody3D", "kind": "KINEMATIC" },
                                { "type": "BoxCollider3D", "size": [2, 0.2, 2] } ] },
    { "key": "wall", "parts": [ { "type": "Transform", "position": [5, 0, 0] }, { "type": "RigidBody3D", "kind": "STATIC" },
                                { "type": "BoxCollider3D", "size": [0.2, 2, 2] } ] },
    { "key": "arm", "parts": [ { "type": "Transform", "position": [-5, 0, 0], "rotation": [0, 0.24740396, 0, 0.96891242], "scale": [2, 2, 2] } ],
      "children": [
        { "key": "rock", "parts": [ { "type": "Transform", "position": [1, 0, 0] }, { "type": "RigidBody3D", "gravityScale": 0, "linearDamping": 0,
                                    "angularDamping": 0, "linearVelocity": [1, 0, 0], "angularVelocity": [0, 1, 0] },
                                    { "type": "SphereCollider3D", "radius": 0.25 } ] }
    ] }
] })";

static void testSync() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(SYNC), rig.reg) && s.failures() == 0);
    rig.physics.flush();
    // 키네마틱: Transform 을 옮기면 다음 스텝에 목표로 감
    Transform3D<>* lift = t3(s, "lift");
    lift->setGlobalPosition(vec3(0, 2, 0));
    rig.physics.step();
    CHECK(nearV(joltPos(rig.physics, *body(s, "lift")), vec3(0, 2, 0), 1e-4f));
    CHECK(nearV(gpos(lift), vec3(0, 2, 0), 0.0f));   // 키네마틱은 쓰지 않음
    // 정적: 옮기면 바로
    t3(s, "wall")->setGlobalPosition(vec3(6, 0, 0));
    rig.physics.step();
    CHECK(nearV(joltPos(rig.physics, *body(s, "wall")), vec3(6, 0, 0), 0.0f));
    // 동적(돌리고 키운 부모 밑): 시작 전역 = 팔 + R(2, 0, 0), 1 초 뒤 +X 로 1 m, 반지름은 부모 스케일로 0.5
    const Transform3D<>* rock = t3(s, "rock");
    const vec3 start = vec3(-5, 0, 0) + quat(0, 0.24740396f, 0, 0.96891242f).rotate(vec3(2, 0, 0));
    const JPH::Shape* rs = shapeOf(*collider<SphereCollider3D>(s, "rock"));
    CHECK(rs && rs->GetSubType() == JPH::EShapeSubType::Sphere && near(static_cast<const JPH::SphereShape*>(rs)->GetRadius(), 0.5f, 1e-6f));
    rig.steps(58);   // 앞 두 스텝 포함 60 스텝 = 1 초
    const vec3 p = gpos(rock);
    std::printf("  sync: rock (%.4f, %.4f, %.4f), expected (%.4f, %.4f, %.4f)\n", p.x, p.y, p.z, start.x + 1.0f, start.y, start.z);
    CHECK(nearV(p, start + vec3(1.0002f, 0, 0), 2e-3f));
    CHECK(nearV(joltPos(rig.physics, *body(s, "rock")), p, 1e-4f));
    // 회전: Transform 전역 회전(열 직교화)이 Jolt 회전과 같음 — 1 rad 돌았음(+ 부모 0.5 rad)
    const cmat4 m = rock->getGlobalTransform();
    const vec3 fwd = vec3(m._13, m._23, m._33) * 0.5f;
    const vec3 jf = joltRot(rig.physics, *body(s, "rock")).rotate(vec3(0, 0, 1));
    CHECK(nearV(fwd, jf, 1e-3f));
    CHECK(nearV(jf, quat::rotation(vec3(0, 1, 0), 1.5f).rotate(vec3(0, 0, 1)), 5e-3f));
    CHECK(rig.physics.stats().failures == 0);
}

// ---------------------------------------------------------------- 모양 다섯·스케일·모양 회전

static const char* SHAPES = R"({ "stage": 1, "nodes": [ )" GROUND R"(,
    { "key": "sphere", "parts": [ { "type": "Transform", "position": [-8, 2, 0] }, { "type": "RigidBody3D" }, { "type": "SphereCollider3D" } ] },
    { "key": "box", "parts": [ { "type": "Transform", "position": [-6, 2, 0] }, { "type": "RigidBody3D" }, { "type": "BoxCollider3D" } ] },
    { "key": "capsule", "parts": [ { "type": "Transform", "position": [-4, 2, 0] }, { "type": "RigidBody3D", "fixedRotation": true },
                                   { "type": "CapsuleCollider3D" } ] },
    { "key": "cylinder", "parts": [ { "type": "Transform", "position": [-2, 2, 0] }, { "type": "RigidBody3D" }, { "type": "CylinderCollider3D" } ] },
    { "key": "hull", "parts": [ { "type": "Transform", "position": [0, 2, 0] }, { "type": "RigidBody3D" },
                                { "type": "ConvexHullCollider3D", "points": [[-0.5, -0.5, -0.5], [0.5, -0.5, -0.5], [-0.5, 0.5, -0.5], [0.5, 0.5, -0.5],
                                                                             [-0.5, -0.5, 0.5], [0.5, -0.5, 0.5], [-0.5, 0.5, 0.5], [0.5, 0.5, 0.5]] } ] },
    { "key": "wide", "parts": [ { "type": "Transform", "position": [2, 2, 0], "scale": [2, 1, 1] }, { "type": "RigidBody3D" }, { "type": "BoxCollider3D" } ] },
    { "key": "tall", "parts": [ { "type": "Transform", "position": [5, 3, 0] }, { "type": "RigidBody3D", "fixedRotation": true },
                                { "type": "BoxCollider3D", "size": [2, 1, 1], "rotation": [0, 0, 0.70710678, 0.70710678] } ] },
    { "key": "big", "parts": [ { "type": "Transform", "position": [8, 3, 0], "scale": [2, 2, 2] }, { "type": "RigidBody3D" },
                               { "type": "ConvexHullCollider3D", "points": [[-0.5, -0.5, -0.5], [0.5, -0.5, -0.5], [-0.5, 0.5, -0.5], [0.5, 0.5, -0.5],
                                                                            [-0.5, -0.5, 0.5], [0.5, -0.5, 0.5], [-0.5, 0.5, 0.5], [0.5, 0.5, 0.5]] } ] }
] })";

static void testShapes() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(SHAPES), rig.reg) && s.failures() == 0);
    rig.physics.flush();
    CHECK(rig.physics.stats().failures == 0 && rig.physics.stats().worldBodies == 9);
    CHECK(shapeOf(*collider<CapsuleCollider3D>(s, "capsule"))->GetSubType() == JPH::EShapeSubType::Capsule);
    CHECK(shapeOf(*collider<CylinderCollider3D>(s, "cylinder"))->GetSubType() == JPH::EShapeSubType::Cylinder);
    CHECK(shapeOf(*collider<ConvexHullCollider3D>(s, "hull"))->GetSubType() == JPH::EShapeSubType::ConvexHull);
    const JPH::Shape* wide = shapeOf(*collider<BoxCollider3D>(s, "wide"));
    CHECK(wide->GetSubType() == JPH::EShapeSubType::Box && nearV(fromJolt(static_cast<const JPH::BoxShape*>(wide)->GetHalfExtent()), vec3(1, 0.5f, 0.5f), 1e-6f));
    // 모양 회전이 있으면 몸의 뿌리 모양은 RotatedTranslatedShape(잎은 회전 없는 상자)
    JPH::BodyInterface& bi = systemOf(rig.physics)->GetBodyInterfaceNoLock();
    CHECK(bi.GetShape(bodyIdOf(*body(s, "tall")))->GetSubType() == JPH::EShapeSubType::RotatedTranslated);
    CHECK(bi.GetShape(bodyIdOf(*body(s, "box")))->GetSubType() == JPH::EShapeSubType::Box);
    rig.steps(240);
    struct Rest { const char* key; float y; } rests[] = {
        { "sphere", 0.5f }, { "box", 0.5f }, { "capsule", 0.75f }, { "cylinder", 0.5f }, { "hull", 0.5f }, { "wide", 0.5f }, { "tall", 1.0f }, { "big", 1.0f },
    };
    for (const Rest& r : rests) {
        const float y = gpos(t3(s, r.key)).y;
        std::printf("  shape %-8s rest y %.4f (expected %.2f)\n", r.key, y, r.y);
        CHECK(near(y, r.y, 0.03f));
    }
    CHECK(rig.physics.stats().failures == 0);
}

// ---------------------------------------------------------------- 컴파운드·걸러내기

static const char* GROUND_STAGE = R"({ "stage": 1, "nodes": [ )" GROUND R"( ] })";
static const char* CART = R"({ "stage": 1, "nodes": [
    { "key": "cart", "parts": [ { "type": "Transform", "position": [0, 3, 0] }, { "type": "RigidBody3D", "fixedRotation": true } ], "children": [
        { "key": "a", "parts": [ { "type": "Transform", "position": [-1, 0, 0] }, { "type": "BoxCollider3D" } ] },
        { "key": "b", "parts": [ { "type": "Transform", "position": [1, 0, 0] }, { "type": "SphereCollider3D", "friction": 0.1 } ] }
    ] }
] })";

static void testCompound() {
    Rig rig;
    Stage ground, cart;
    CHECK(ground.place(parseOk(GROUND_STAGE), rig.reg) && cart.place(parseOk(CART), rig.reg));
    rig.physics.flush();
    CHECK(rig.physics.stats().worldBodies == 2 && rig.physics.stats().bodies == 1 && rig.physics.stats().shapes == 3);
    JPH::BodyInterface& bi = systemOf(rig.physics)->GetBodyInterfaceNoLock();
    const JPH::RefConst<JPH::Shape> root = bi.GetShape(bodyIdOf(*body(cart, "cart")));
    CHECK(root->GetSubType() == JPH::EShapeSubType::StaticCompound &&
          static_cast<const JPH::StaticCompoundShape*>(root.GetPtr())->GetNumSubShapes() == 2);
    CHECK(collider<BoxCollider3D>(cart, "a")->rec->body == body(cart, "cart")->rec && collider<BoxCollider3D>(cart, "a")->rec->ownBody == 0xFFFFFFFFu);
    rig.steps(180);
    CHECK(near(gpos(t3(cart, "cart")).y, 0.5f, 0.03f) && near(gpos(t3(cart, "b")).y, 0.5f, 0.03f) && near(gpos(t3(cart, "b")).x, 1.0f, 1e-3f));
    // 몸을 품은 장을 내리면 몸이 사라짐
    cart.unload();
    reap();
    rig.physics.step();
    CHECK(rig.physics.stats().bodies == 0 && rig.physics.stats().shapes == 1 && rig.physics.stats().worldBodies == 1 && rig.physics.stats().pending == 0);
}

static const char* FILTER = R"({ "stage": 1, "nodes": [
    { "key": "ground", "parts": [ { "type": "Transform", "position": [0, -0.5, 0] }, { "type": "BoxCollider3D", "size": [40, 1, 40], "mask": 1 } ] },
    { "key": "ghost", "parts": [ { "type": "Transform", "position": [-5, 2, 0] }, { "type": "RigidBody3D" },
                                 { "type": "SphereCollider3D", "mask": 4294967294 } ] },
    { "key": "duo", "parts": [ { "type": "Transform", "position": [5, 3, 0] }, { "type": "RigidBody3D", "fixedRotation": true } ], "children": [
        { "key": "hi", "parts": [ { "type": "Transform" }, { "type": "BoxCollider3D" } ] },
        { "key": "lo", "parts": [ { "type": "Transform", "position": [0, -1, 0] }, { "type": "BoxCollider3D", "category": 2 } ] }
    ] }
] })";

static void testFilter() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(FILTER), rig.reg) && s.failures() == 0);
    rig.steps(120);
    // 몸 단위: ghost 의 mask 가 바닥 category(1)를 빼 → 뚫고 떨어짐
    CHECK(gpos(t3(s, "ghost")).y < -1.0f);
    // 모양 단위: lo(category 2)는 바닥 mask(1)에 걸러지고 hi 만 얹힘 → duo y ≈ 0.5(lo 는 바닥 속)
    std::printf("  filter: duo rest y %.4f, layers %u\n", gpos(t3(s, "duo")).y, rig.physics.stats().layers);
    CHECK(near(gpos(t3(s, "duo")).y, 0.5f, 0.03f));
    CHECK(rig.physics.stats().layers == 3);   // 바닥(1, 1, 정지)·ghost(1, ~1)·duo(3, ~0)
}

// ---------------------------------------------------------------- 센서

static const char* SENSOR = R"({ "stage": 1, "nodes": [ )" GROUND R"(,
    { "key": "zone", "parts": [ { "type": "Transform", "position": [0, 2, 0] }, { "type": "BoxCollider3D", "size": [2, 1, 2], "sensor": true } ] },
    { "key": "ball", "parts": [ { "type": "Transform", "position": [0, 5, 0] }, { "type": "RigidBody3D" }, { "type": "SphereCollider3D", "radius": 0.25 } ] }
] })";

static void testSensor() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(SENSOR), rig.reg));
    const Entity zone = s.find(StageKey("zone")), ball = s.find(StageKey("ball"));
    int begins = 0, ends = 0, contactsWithZone = 0;
    for (int i = 0; i < 180; ++i) {
        rig.physics.step();
        for (const PhysicsEvent3D& e : rig.physics.stepEvents()) {
            if (e.kind == PhysicsEvent3DKind::SENSOR_BEGIN) {
                ++begins;
                CHECK(e.nodeA == zone && e.nodeB == ball && e.validA && e.validB && e.bodyB == ball);
            }
            if (e.kind == PhysicsEvent3DKind::SENSOR_END) {
                ++ends;
                CHECK(e.nodeA == zone && e.nodeB == ball);
            }
            if ((e.kind == PhysicsEvent3DKind::CONTACT_BEGIN || e.kind == PhysicsEvent3DKind::HIT) && (e.nodeA == zone || e.nodeB == zone)) { ++contactsWithZone; }
        }
    }
    CHECK(begins == 1 && ends == 1 && contactsWithZone == 0);
    CHECK(near(gpos(t3(s, "ball")).y, 0.25f, 0.03f));   // 센서는 막지 않음
}

// ---------------------------------------------------------------- 지운 모양의 이벤트 무효

static const char* BALL_ONLY = R"({ "stage": 1, "nodes": [
    { "key": "ball", "parts": [ { "type": "Transform", "position": [0, 1, 0] }, { "type": "RigidBody3D" }, { "type": "SphereCollider3D" } ] } ] })";

static void testInvalidate() {
    Rig rig;
    Stage ground, ball;
    CHECK(ground.place(parseOk(GROUND_STAGE), rig.reg) && ball.place(parseOk(BALL_ONLY), rig.reg));
    bool begun = false;
    for (int i = 0; i < 60 && !begun; ++i) {
        rig.physics.step();
        for (const PhysicsEvent3D& e : rig.physics.stepEvents()) { begun = begun || e.kind == PhysicsEvent3DKind::CONTACT_BEGIN; }
    }
    CHECK(begun);
    const Entity ballNode = ball.find(StageKey("ball"));
    const bool ballIsA = rig.physics.stepEvents()[0].nodeA == ballNode;
    ball.unload();
    reap();   // 부품이 수거되며 레코드가 모양을 지우고 이벤트를 무효로
    const PhysicsEvent3D& e = rig.physics.stepEvents()[0];
    CHECK(ballIsA ? (!e.validA && e.validB && detail::EntityInternal::isEmpty(e.nodeA)) : (!e.validB && e.validA && detail::EntityInternal::isEmpty(e.nodeB)));
    rig.physics.step();
    int endsSeen = 0;
    for (const PhysicsEvent3D& x : rig.physics.stepEvents()) {
        if (x.kind == PhysicsEvent3DKind::CONTACT_END) {
            ++endsSeen;
            CHECK(!(x.validA && x.validB));
        }
    }
    std::printf("  invalidate: end events after removal %d\n", endsSeen);
    CHECK(rig.physics.stats().worldBodies == 1);
}

// ---------------------------------------------------------------- 질의

static const char* QUERY = R"({ "stage": 1, "nodes": [ )" GROUND R"(,
    { "key": "crate", "parts": [ { "type": "Transform", "position": [0, 1, 0] }, { "type": "BoxCollider3D", "category": 2 } ] },
    { "key": "orb", "parts": [ { "type": "Transform", "position": [3, 0.5, 0] }, { "type": "SphereCollider3D" } ] }
] })";

static void testQueries() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(QUERY), rig.reg));
    const Entity crate = s.find(StageKey("crate")), orb = s.find(StageKey("orb")), groundNode = s.find(StageKey("ground"));
    PhysicsHit3D h;
    CHECK(rig.physics.rayCast(vec3(0, 5, 0), vec3(0, -5, 0), &h));   // 질의 앞 flush
    CHECK(h.node == crate && detail::EntityInternal::isEmpty(h.body) && near(h.fraction, 0.35f, 1e-4f) && nearV(h.point, vec3(0, 1.5f, 0), 1e-4f) &&
          nearV(h.normal, vec3(0, 1, 0), 1e-4f));
    Array<PhysicsHit3D> all;
    CHECK(rig.physics.rayCastAll(vec3(0, 5, 0), vec3(0, -5, 0), &all) == 2);
    CHECK(all[0].node == crate && all[1].node == groundNode && near(all[1].point.y, 0.0f, 1e-4f) && all[0].fraction < all[1].fraction);
    PhysicsQueryFilter3D noCrates;
    noCrates.mask = ~2u;
    CHECK(rig.physics.rayCast(vec3(0, 5, 0), vec3(0, -5, 0), &h, noCrates) && h.node == groundNode);
    CHECK(!rig.physics.rayCast(vec3(0, 5, 0), vec3(0, 4, 0), &h));
    CHECK(rig.physics.overlap(PhysicsQueryShape3D::sphere(vec3(3, 0.5f, 0), 0.1f), &all) == 1 && all[0].node == orb);
    CHECK(rig.physics.overlap(PhysicsQueryShape3D::box(vec3(1.5f, 0.75f, 0), vec3(2, 0.1f, 0.1f)), &all) == 2);   // crate·orb(바닥 위)
    CHECK(rig.physics.overlapPoint(vec3(0, 1, 0), &all) == 1 && all[0].node == crate && nearV(all[0].point, vec3(0, 1, 0), 0.0f));
    CHECK(rig.physics.overlapBounds(vec3(-0.1f, 0.9f, -0.1f), vec3(0.1f, 1.1f, 0.1f), &all) == 1 && all[0].node == crate &&
          uint32_t(all[0].shape) == 0xFFFFFFFFu);
    CHECK(rig.physics.overlapBounds(vec3(-0.1f, 0.9f, -0.1f), vec3(0.1f, 1.1f, 0.1f), &all, noCrates) == 0);
    CHECK(rig.physics.shapeCast(PhysicsQueryShape3D::sphere(vec3(-3, 1, 0), 0.25f), vec3(6, 0, 0), &h));
    std::printf("  shape cast: fraction %.5f point (%.4f, %.4f, %.4f) normal (%.4f, %.4f, %.4f)\n", h.fraction, h.point.x, h.point.y, h.point.z, h.normal.x,
                h.normal.y, h.normal.z);
    CHECK(h.node == crate && near(h.fraction, 2.25f / 6.0f, 1e-3f) && near(h.point.x, -0.5f, 1e-3f) && nearV(h.normal, vec3(-1, 0, 0), 1e-3f));
    CHECK(rig.physics.overlap(PhysicsQueryShape3D::sphere(vec3(0, 0, 0), 0.0f), &all) == 0);   // 잘못된 질의 모양
    CHECK(!rig.physics.shapeCast(PhysicsQueryShape3D::box(vec3(0, 0, 0), vec3(-1, 1, 1)), vec3(1, 0, 0), &h));
    CHECK(rig.physics.rayCastAll(vec3(NAN, 0, 0), vec3(0, 0, 0), &all) == 0);
}

// ---------------------------------------------------------------- 표면 속도

static const char* BELT = R"({ "stage": 1, "nodes": [
    { "key": "belt", "parts": [ { "type": "Transform", "position": [0, -0.5, 0] }, { "type": "BoxCollider3D", "size": [20, 1, 4], "tangentSpeed": [1, 0, 0] } ] },
    { "key": "parcel", "parts": [ { "type": "Transform", "position": [0, 0.5, 0] }, { "type": "RigidBody3D" }, { "type": "BoxCollider3D" } ] },
    { "key": "back", "parts": [ { "type": "Transform", "position": [0, -0.5, 10], "rotation": [0, 1, 0, 0] },
                                { "type": "BoxCollider3D", "size": [20, 1, 4], "tangentSpeed": [1, 0, 0] } ] },
    { "key": "parcel2", "parts": [ { "type": "Transform", "position": [0, 0.5, 10] }, { "type": "RigidBody3D" }, { "type": "BoxCollider3D" } ] }
] })";

static void testTangent() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(BELT), rig.reg));
    rig.steps(120);
    const vec3 a = gpos(t3(s, "parcel")), b = gpos(t3(s, "parcel2"));
    std::printf("  conveyor: parcel x %.4f (belt +X), parcel2 x %.4f (belt turned 180 deg)\n", a.x, b.x);
    CHECK(a.x > 0.5f && a.x < 2.1f && near(a.z, 0.0f, 1e-2f));   // 띠 지역 +X 로 실려 감(2 초 × 1 m/s 아래)
    CHECK(b.x < -0.5f && b.x > -2.1f);                            // 돌린 띠는 −X
}

// ---------------------------------------------------------------- 칸 오류

static void testErrors() {
    Rig rig;
    struct Bad { const char* text; } bads[] = {
        { R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "Transform" }, { "type": "SphereCollider3D", "radius": 0 } ] } ] })" },
        { R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "Transform" }, { "type": "BoxCollider3D", "size": [1, -1, 1] } ] } ] })" },
        { R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "Transform" }, { "type": "CapsuleCollider3D", "halfHeight": 0 } ] } ] })" },
        { R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "Transform" }, { "type": "BoxCollider3D", "density": 0 } ] } ] })" },
        { R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "Transform" }, { "type": "BoxCollider3D", "friction": -1 } ] } ] })" },
        { R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "Transform" }, { "type": "ConvexHullCollider3D", "points": [[0, 0, 0], [1, 0, 0], [0, 1, 0]] } ] } ] })" },
        { R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "Transform" }, { "type": "RigidBody3D", "linearDamping": -1 } ] } ] })" },
        { R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "Transform" }, { "type": "BoxCollider3D" }, { "type": "SphereCollider3D" } ] } ] })" },
    };
    for (const Bad& b : bads) {
        Stage s;
        s.place(parseOk(b.text), rig.reg);
        CHECK(s.failures() >= 1);
    }
    // 놓기 훅이 걸러내지 못한 것(점이 다 겹친 볼록 껍질)은 만들 때 알리고 failures
    Stage s;
    CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "Transform" }, { "type": "ConvexHullCollider3D",
        "points": [[1, 1, 1], [1, 1, 1], [1, 1, 1], [1, 1, 1]] } ] } ] })"), rig.reg) && s.failures() == 0);
    rig.physics.flush();
    CHECK(rig.physics.stats().failures == 1 && rig.physics.stats().pending == 0);
    reap();
}

// ---------------------------------------------------------------- 결정성

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = static_cast<const unsigned char*>(p);
    for (size_t i = 0; i < n; ++i) { h = (h ^ b[i]) * 1099511628211ull; }
    return h;
}

static uint64_t runPile() {
    Rig rig;
    StageBuilder bld;
    const int32_t g = bld.addNode("ground");
    bld.addPart(g, "Transform").set("position", vec3(0, -0.5f, 0));
    bld.addPart(g, "BoxCollider3D").set("size", vec3(40, 1, 40));
    for (int i = 0; i < 40; ++i) {
        char key[8];
        std::snprintf(key, sizeof key, "p%d", i);
        const int32_t n = bld.addNode(key);
        const float x = float(i % 4) * 0.7f - 1.0f, z = float((i / 4) % 3) * 0.6f - 0.6f;
        bld.addPart(n, "Transform").set("position", vec3(x, 1.0f + float(i) * 0.6f, z)).set("rotation", quat::rotation(vec3(0.3f, 1, 0.2f).normal(), float(i)));
        bld.addPart(n, "RigidBody3D");
        if (i % 3 == 0) { bld.addPart(n, "SphereCollider3D").set("radius", 0.3f).set("hitEvents", true); }
        else if (i % 3 == 1) { bld.addPart(n, "BoxCollider3D").set("size", vec3(0.5f, 0.4f, 0.6f)); }
        else { bld.addPart(n, "CapsuleCollider3D").set("halfHeight", 0.2f).set("radius", 0.2f); }
    }
    Stage s;
    CHECK(s.place(bld.build(), rig.reg) && s.failures() == 0);
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < 180; ++i) {
        rig.physics.step();
        for (const PhysicsEvent3D& e : rig.physics.stepEvents()) {
            const float v[7] = { float(e.kind), e.point.x, e.point.y, e.point.z, e.normal.x, e.normal.y, e.strength };
            h = fnv(h, v, sizeof v);
        }
    }
    for (int i = 0; i < 40; ++i) {
        char key[8];
        std::snprintf(key, sizeof key, "p%d", i);
        const cmat4 m = t3(s, key)->getGlobalTransform();
        h = fnv(h, &m, sizeof m);
    }
    return h;
}

static void testDeterminism() {
    const uint64_t a = runPile(), b = runPile();
    std::printf("  pile 40 x 180 steps (stage) pose+event hash %016llx\n", static_cast<unsigned long long>(a));
    CHECK(a == b);
    reap();
}

// ---------------------------------------------------------------- 스텝 작업

static void testUpdator() {
    StageSceneContext ctx(nullptr);
    PhysicsWorld3D physics;
    StageRegistry reg;
    CHECK(ctx.registerParts<TestMaterial>(reg) && physics.registerParts(reg) && physics.running());
    Stage s;
    CHECK(s.place(parseOk(DROP), reg));
    const uint64_t before = physics.stats().steps;
    Updator::update(Duration::ms(100));   // 16,667µs 주기: 100,000µs 안에 다섯 번
    CHECK(physics.stats().steps - before == 5);
    CHECK(physics.tickEvents().empty());   // tick 끝(PRIORITY_PHYSICS3D_TICK)에서 비움
    CHECK(gpos(t3(s, "ball")).y < 2.0f);
    physics.setRunning(false);
    Updator::update(Duration::ms(100));
    CHECK(physics.stats().steps - before == 5);
    CHECK(physics.setStepPeriod(Duration::us(10'000)));
    physics.setRunning(true);
    Updator::update(Duration::ms(55));
    CHECK(physics.stats().steps - before == 10);
    s.unload();

    PhysicsWorld3D tool;
    StageRegistry editReg;
    editReg.setEditing(true);
    CHECK(tool.registerParts(editReg) && !tool.running());
    CHECK(!tool.registerParts(editReg));   // 이름 겹침
}

// ---------------------------------------------------------------- 디버그 그리기

static void testDebugDraw() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(DROP), rig.reg));
    DebugDraw3D draw;
    CHECK(draw.create());
    const int commits = g_fake3dCommits;
    rig.physics.setDebugDraw(&draw, PhysicsWorld3D::DRAW_WIREFRAME);   // 켜면 바로 지금 월드를 그림
    const uint32_t wire = draw.lineCount();
    CHECK(g_fake3dCommits == commits + 1 && wire > 0 && draw.triangleCount() == 0);
    rig.physics.setDebugDraw(&draw, PhysicsWorld3D::DRAW_SHAPES);
    CHECK(draw.triangleCount() > 0 && draw.lineCount() == 0);
    rig.physics.setDebugDraw(&draw, PhysicsWorld3D::DRAW_WIREFRAME | PhysicsWorld3D::DRAW_BOUNDS);
    CHECK(draw.lineCount() == wire + 24);   // 몸 둘의 경계 상자 모서리 12 개씩
    rig.steps(45);   // 공이 바닥에 닿음(아직 잠들지 않음 — 잠든 몸은 접촉 제약이 없어 접점도 안 그림)
    rig.physics.setDebugDraw(&draw, PhysicsWorld3D::DRAW_WIREFRAME | PhysicsWorld3D::DRAW_CONTACTS);
    rig.physics.step();
    std::printf("  debug draw: wireframe lines %u, with contacts %u, solid triangles drawn earlier\n", wire, draw.lineCount());
    CHECK(draw.lineCount() > wire);   // 접점 화살표(스텝 동안 그림)
    rig.physics.setDebugDraw(nullptr, 0);
    const int off = g_fake3dCommits;
    rig.physics.step();
    CHECK(g_fake3dCommits == off && rig.physics.debugDrawFlags() == 0);
}

int runWorldTests(int* checks) {
    testBasics();
    testDrop();
    testSync();
    testShapes();
    testCompound();
    testFilter();
    testSensor();
    testInvalidate();
    testQueries();
    testTangent();
    testErrors();
    testDeterminism();
    testUpdator();
    testDebugDraw();
    reap();
    *checks = g_checks;
    return g_failed;
}
