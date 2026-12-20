// 3D 물리 맥락(spec-59 PJ2) CPU 단위 시험 — test_physics3d.cpp(Jolt 날 시험)의 main 이 부릅니다.
//   맥락 값(기본·거절), 놓기·떨어져 내려앉기·이벤트(접촉 시작·hit, 두 보기), 동기화 셋(동적 물리 → Transform·돌리고 키운 부모 밑 동적,
//   키네마틱 Transform → 목표, 정적 옮김), 모양 다섯(구·상자·캡슐·원기둥·볼록 껍질)과 노드 스케일·모양 회전, 컴파운드(조상 몸 하나에
//   자식 모양 둘 → StaticCompoundShape, 장 내림 뒤 몸 지움), 걸러내기(몸 단위 mask·컴파운드 안 모양 단위), 센서(들어옴·나감, 막지 않음),
//   지운 모양의 이벤트 무효, 질의(레이·모든 레이·걸러내기·겹침·점·경계·모양 던지기·잘못된 질의 모양), 표면 속도(컨베이어 부호·돌린 띠),
//   칸 오류, 같은 입력 두 번 자세·이벤트 해시, 스텝 작업(Updator)·tick 비움·편집 표식, 디버그 그리기(가짜 DebugDraw3D 로 선·삼각형 수).
//   PJ3: 메시 콜라이더(메모리 팩의 CPU 사본 .yrmesh — 바닥 감김·뒤집은 노드·부분·동적이면 볼록 껍질·convex·칸 오류), 높이장(표본 높이·배율·
//   구멍·동적 몸 거절·칸 오류), 짓기 시간 수치(격자 메시 삼각형 1만·10만·100만, 볼록 껍질 정점 1만·10만, 높이장 257²·1025² — ASan 판은 뺌).
//   PJ4: 한 방향 발판(위에서 막음·아래에서 지나감·빠른 연속 충돌 몸·얹힌 상자 안 잠김·뒤집은 발판)·내려 통과(짝·풀림·지우면 사라짐·거절),
//   캐릭터(땅 상태·안쪽 몸 레이·경계 질의, 걷기·계단·벽·30° 오름·60° 못 오름·순간 이동, 키네마틱 발판 실려 가기·점프 높이·상자 밀기·센서·
//   캐릭터끼리·한 방향 발판 올라섬·내려 통과, 칸 오류, 같은 입력 두 번 자세 해시).
// GPU 가 없으므로 그래픽스 앞면은 tests/unit/stage 의 가짜(fake_gfx)와 이 폴더의 fake_draw3d 를 씁니다.

#include "../../../src/physics/yr_physics_world3d_jolt.h"
#include "../../../src/scene/yr_stage_scene.h"
#include "../../../src/scene/yr_debug_draw3d.h"
#include "../../../src/core/yr_update.h"
#include "../../../src/core/yr_mesh_format.h"
#include "../../../src/core/yr_pack_format.h"
#include "../../../src/core/yr_time.h"
#include "../../../src/platform/yr_file.h"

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

// ---------------------------------------------------------------- PJ3 메시·높이장

/// 메모리 팩(test_stage_scene.cpp 의 MemoryPack 과 같은 꼴 — 항목은 (타입, 경로) 차례, 압축 없음). 붙인 팩은 프로세스 끝까지 남음.
class MemoryPack {
public:
    void add(AssetType type, const char* path, String bytes) { files.pushBack({ type, path, std::move(bytes) }); }
    bool attach() {
        Array<size_t> order(files.size());
        for (size_t i = 0; i < order.size(); ++i) { order[i] = i; }
        auto less = [&](size_t a, size_t b) {
            return files[a].type != files[b].type ? uint32_t(files[a].type) < uint32_t(files[b].type) : files[a].path < files[b].path;
        };
        for (size_t i = 0; i < order.size(); ++i) {
            for (size_t j = i + 1; j < order.size(); ++j) {
                if (less(order[j], order[i])) { std::swap(order[i], order[j]); }
            }
        }
        String paths = "t";
        paths.pushBack('\0');
        Array<PackEntry> entries;
        String region;
        for (size_t i : order) {
            PackEntry e{};
            e.type = files[i].type;
            e.pathOffset = uint32_t(paths.size());
            e.pathLength = uint32_t(files[i].path.size());
            paths += files[i].path;
            paths.pushBack('\0');
            e.region = 0;
            while (region.size() % 8) { region.pushBack('\0'); }
            e.offset = region.size();
            e.size = files[i].bytes.size();
            region += files[i].bytes;
            entries.pushBack(e);
        }
        PackFileHeader h{};
        h.magic = PACK_FILE_MAGIC;
        h.version = PACK_FILE_VERSION;
        h.bundleCount = 1;
        h.regionCount = 1;
        h.entryCount = uint32_t(entries.size());
        h.pathBytes = uint32_t(paths.size());
        size_t tableEnd = sizeof(h) + sizeof(PackBundle) + sizeof(PackRegion) + entries.size() * sizeof(PackEntry) + paths.size();
        const size_t regionOffset = (tableEnd + 7) & ~size_t(7);
        h.fileSize = regionOffset + region.size();
        PackBundle b{ 0, 1, 0, 1 };
        PackRegion g{};
        g.codec = PackCodec::NONE;
        g.bundle = 0;
        g.offset = regionOffset;
        g.storedSize = region.size();
        g.rawSize = region.size();
        bytes.assign(size_t(h.fileSize), 0);
        uint8_t* p = bytes.data();
        std::memcpy(p, &h, sizeof(h)); p += sizeof(h);
        std::memcpy(p, &b, sizeof(b)); p += sizeof(b);
        std::memcpy(p, &g, sizeof(g)); p += sizeof(g);
        if (!entries.empty()) { std::memcpy(p, entries.data(), entries.size() * sizeof(PackEntry)); }
        p += entries.size() * sizeof(PackEntry);
        std::memcpy(p, paths.data(), paths.size());
        std::memcpy(bytes.data() + regionOffset, region.data(), region.size());
        return attachAssetPack(bytes.data(), bytes.size());
    }
private:
    struct File { AssetType type; String path; String bytes; };
    Array<File> files;
    Array<uint8_t> bytes;
};

/// CPU 사본만 든 .yrmesh(단계 하나, 부분마다 인덱스 범위).
static String cpuMesh(const Array<float>& pos, const Array<uint32_t>& idx, const Array<uint32_t>& partCounts) {
    MeshFileHeader h{};
    h.magic = MESH_FILE_MAGIC;
    h.version = MESH_FILE_VERSION;
    h.flags = MESH_FILE_CPU_COPY;
    h.vertexCount = uint32_t(pos.size() / 3);
    h.positionFormat = uint32_t(MeshPositionFormat::FLOAT3);
    h.indexCount = uint32_t(idx.size());
    h.indexSize = 4;
    h.partCount = uint32_t(partCounts.size());
    h.lodCount = 1;
    h.materialSlotCount = h.partCount;
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (size_t i = 0; i < pos.size(); ++i) {
        lo[i % 3] = pos[i] < lo[i % 3] ? pos[i] : lo[i % 3];
        hi[i % 3] = pos[i] > hi[i % 3] ? pos[i] : hi[i % 3];
    }
    h.bounds = { { lo[0], lo[1], lo[2] }, { hi[0], hi[1], hi[2] }, { (lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f },
                 std::sqrt((hi[0] - lo[0]) * (hi[0] - lo[0]) + (hi[1] - lo[1]) * (hi[1] - lo[1]) + (hi[2] - lo[2]) * (hi[2] - lo[2])) * 0.5f };
    MeshFileLod lod{ 0.0f, 0 };
    String s;
    s.append(reinterpret_cast<const char*>(&h), sizeof(h));
    s.append(reinterpret_cast<const char*>(&lod), sizeof(lod));
    uint32_t first = 0;
    for (size_t k = 0; k < partCounts.size(); ++k) {
        MeshFilePart part{ first, partCounts[k], uint32_t(k), 0, h.bounds };
        s.append(reinterpret_cast<const char*>(&part), sizeof(part));
        first += partCounts[k];
    }
    s.append(reinterpret_cast<const char*>(pos.data()), pos.size() * sizeof(float));
    s.append(reinterpret_cast<const char*>(idx.data()), idx.size() * sizeof(uint32_t));
    return s;
}

/// 바닥 사각형(부분 0 — y = 0, [-2, 2]², 엔진 앞면 = 위에서 보아 시계) + 사면체(부분 1 — 원점 둘레).
static String floorAndTetra() {
    const Array<float> pos = { -2, 0, -2, -2, 0, 2, 2, 0, 2, 2, 0, -2,
                               0, 0.5f, 0, -0.5f, -0.3f, -0.3f, 0.5f, -0.3f, -0.3f, 0, -0.3f, 0.5f };
    const Array<uint32_t> idx = { 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 4, 7, 5, 5, 7, 6 };
    return cpuMesh(pos, idx, { 6, 12 });
}

/// n×n 칸 격자(삼각형 2n²) — y = amp·sin(x)·cos(z)(amp 0 이면 평면). [0, n]² 위.
static String gridMesh(uint32_t n, float amp) {
    Array<float> pos;
    Array<uint32_t> idx;
    pos.reserve(size_t(n + 1) * (n + 1) * 3);
    idx.reserve(size_t(n) * n * 6);
    for (uint32_t z = 0; z <= n; ++z) {
        for (uint32_t x = 0; x <= n; ++x) {
            pos.pushBack(float(x));
            pos.pushBack(amp * std::sin(float(x) * 0.37f) * std::cos(float(z) * 0.29f));
            pos.pushBack(float(z));
        }
    }
    for (uint32_t z = 0; z < n; ++z) {
        for (uint32_t x = 0; x < n; ++x) {
            const uint32_t a = z * (n + 1) + x, b = a + (n + 1), c = b + 1, d = a + 1;
            idx.pushBack(a); idx.pushBack(b); idx.pushBack(c);
            idx.pushBack(a); idx.pushBack(c); idx.pushBack(d);
        }
    }
    return cpuMesh(pos, idx, { uint32_t(idx.size()) });
}

static const uint32_t GRID_SIZES[3] = { 71, 224, 708 };     // 삼각형 1.0만·10.0만·100.3만
static const uint32_t HULL_SIZES[2] = { 99, 315 };          // 정점 1.0만·9.99만

static StageRecord stageOf(const String& text) {
    StageRecord r;
    uint32_t line = 0;
    const StageRecord::Result res = StageRecord::parse(text.data(), text.size(), &r, &line);
    CHECK(res == StageRecord::Result::OK);
    return r;
}

static void testMesh(AssetManager& assets) {
    Rig rig;
    Stage s;
    CHECK(s.loadSync(assets, "mesh.yrstage", rig.reg));
    CHECK(s.failures() == 0);
    rig.physics.flush();
    CHECK(rig.physics.stats().failures == 0);
    const MeshCollider3D* floor = collider<MeshCollider3D>(s, "floor");
    CHECK(floor && shapeOf(*floor) && shapeOf(*floor)->GetSubType() == JPH::EShapeSubType::Mesh);
    CHECK(floor && floor->rec->ownBody != 0xFFFFFFFFu);
    // 감김: 엔진 앞면이 위 — 위에서 맞고(법선 +Y), 아래에서는 못 맞음(뒷면)
    PhysicsHit3D hit;
    CHECK(rig.physics.rayCast(vec3(0.5f, 3, 0.5f), vec3(0.5f, -3, 0.5f), &hit) && near(hit.point.y, 0.0f, 1e-4f) && hit.normal.y > 0.99f);
    CHECK(!rig.physics.rayCast(vec3(0.5f, -3, 0.5f), vec3(0.5f, -1, 0.5f), &hit));
    // 뒤집은 노드(scale x −1, 자리 (10, 0, 0)): 감김을 바꿔 앞면이 그대로 위
    CHECK(rig.physics.rayCast(vec3(10.5f, 3, 0.5f), vec3(10.5f, -3, 0.5f), &hit) && near(hit.point.y, 0.0f, 1e-4f) && hit.normal.y > 0.99f);
    CHECK(!rig.physics.rayCast(vec3(10.5f, -3, 0.5f), vec3(10.5f, -1, 0.5f), &hit));
    // 키운 노드(scale 2, 자리 (20, 1, 0)): 바닥이 [-4, 4] 로 — x 3.5 에서 맞음
    CHECK(rig.physics.rayCast(vec3(23.5f, 3, 0), vec3(23.5f, -3, 0), &hit) && near(hit.point.y, 1.0f, 1e-4f));
    // 동적 몸 아래 → 쓰인 정점(사면체 부분)의 볼록 껍질, 정적 convex → 볼록 껍질(사면체 + 바닥 정점 전부 = 부분 −1)
    const MeshCollider3D* gem = collider<MeshCollider3D>(s, "gem");
    CHECK(gem && shapeOf(*gem) && shapeOf(*gem)->GetSubType() == JPH::EShapeSubType::ConvexHull);
    const MeshCollider3D* lump = collider<MeshCollider3D>(s, "lump");
    CHECK(lump && shapeOf(*lump) && shapeOf(*lump)->GetSubType() == JPH::EShapeSubType::ConvexHull);
    if (lump && shapeOf(*lump)) {
        const JPH::AABox b = shapeOf(*lump)->GetLocalBounds();
        std::printf("  mesh: convex lump bounds (%.3f, %.3f, %.3f) - (%.3f, %.3f, %.3f)\n", b.mMin.GetX(), b.mMin.GetY(), b.mMin.GetZ(), b.mMax.GetX(),
                    b.mMax.GetY(), b.mMax.GetZ());
        // Jolt 볼록 껍질은 질량 중심이 원점 — 폭으로 봄: 바닥 4 × (0.5 − (−0.3)) × 4
        const JPH::Vec3 e = b.GetSize();
        CHECK(near(e.GetX(), 4.0f, 1e-3f) && near(e.GetY(), 0.8f, 1e-3f) && near(e.GetZ(), 4.0f, 1e-3f));
    }
    // 사면체가 바닥에 내려앉음(맨 아래 꼭짓점 y −0.3 → 몸 원점 y 약 0.3)
    rig.steps(150);
    const vec3 g = joltPos(rig.physics, *body(s, "gem"));
    std::printf("  mesh: gem rests at y %.3f (hull from the tetra part, dynamic)\n", g.y);
    CHECK(g.y > 0.25f && g.y < 0.35f && near(g.x, 0.0f, 0.2f));
    s.unload();
    reap();
    rig.physics.flush();
    CHECK(rig.physics.stats().worldBodies == 0);

    // 칸 오류: 단계 밖·부분 밖·없는 애셋
    for (const char* bad : { "meshbad_lod.yrstage", "meshbad_part.yrstage" }) {
        Stage b;
        b.loadSync(assets, bad, rig.reg);
        CHECK(b.failures() == 1);
    }
    {
        Stage b;
        CHECK(!b.loadSync(assets, "meshbad_missing.yrstage", rig.reg) || b.failures() > 0);
    }
}

static void testHeightField() {
    Rig rig;
    // 5×5 그릇, 칸 1, 자리 (-2, 0, -2): 표본 (x, z) = heights[z·5 + x]. 가장자리 0.5, 안 고리 0, 가운데 (2, 2) −0.5, (4, 4) 는 −5(구멍 문턱 −1 아래)
    const char* text = R"({ "stage": 1, "nodes": [
  { "key": "land", "parts": [ { "type": "Transform" }, { "type": "HeightFieldCollider3D", "offset": [-2, 0, -2], "holeBelow": -1,
      "heights": [0.5, 0.5, 0.5, 0.5, 0.5,  0.5, 0, 0, 0, 0.5,  0.5, 0, -0.5, 0, 0.5,  0.5, 0, 0, 0, 0.5,  0.5, 0.5, 0.5, 0.5, -5] } ] },
  { "key": "tall", "parts": [ { "type": "Transform", "position": [20, 0, 0], "scale": [2, 3, 2] },
      { "type": "HeightFieldCollider3D", "scale": [1, 2, 1], "heights": [1, 1, 1, 1, 1, 1, 1, 1, 1] } ] },
  { "key": "ball", "parts": [ { "type": "Transform", "position": [-1.5, 3, -1.5] }, { "type": "RigidBody3D" }, { "type": "SphereCollider3D", "radius": 0.25 } ] }
] })";
    Stage s;
    CHECK(s.place(parseOk(text), rig.reg) && s.failures() == 0);
    rig.physics.flush();
    CHECK(rig.physics.stats().failures == 0);
    const HeightFieldCollider3D* land = collider<HeightFieldCollider3D>(s, "land");
    CHECK(land && shapeOf(*land) && shapeOf(*land)->GetSubType() == JPH::EShapeSubType::HeightField);
    PhysicsHit3D hit;
    CHECK(rig.physics.rayCast(vec3(0, 3, 0), vec3(0, -3, 0), &hit) && near(hit.point.y, -0.5f, 0.01f) && hit.normal.y > 0.0f);   // 가운데 바닥
    CHECK(rig.physics.rayCast(vec3(-1, 3, -1), vec3(-1, -3, -1), &hit) && near(hit.point.y, 0.0f, 0.01f));
    CHECK(rig.physics.rayCast(vec3(-1.5f, 3, 0), vec3(-1.5f, -3, 0), &hit) && near(hit.point.y, 0.25f, 0.01f));   // 칸 변 위 보간
    // 구멍: (4, 4) 표본이 구멍이라 그 둘레 칸의 삼각형이 없음
    CHECK(!rig.physics.rayCast(vec3(1.9f, 3, 1.9f), vec3(1.9f, -3, 1.9f), &hit));
    // 노드 스케일 (2, 3, 2) × scale (1, 2, 1): 3×3 표본이 [20, 24]² 위, 높이 1·2·3 = 6
    CHECK(rig.physics.rayCast(vec3(21, 10, 1), vec3(21, -1, 1), &hit) && near(hit.point.y, 6.0f, 0.02f));
    rig.steps(120);
    const vec3 b = joltPos(rig.physics, *body(s, "ball"));
    std::printf("  height field: ball rests at (%.3f, %.3f, %.3f)\n", b.x, b.y, b.z);
    CHECK(b.y > -0.5f && b.y < 0.3f && std::fabs(b.x) < 1.5f && std::fabs(b.z) < 1.5f);   // 그릇 안으로 굴러 들어감
    s.unload();
    reap();

    // 동적 몸 아래 높이장은 만들기 실패, N×N 아님·N < 3·scale 0 은 칸 오류
    {
        Stage d;
        CHECK(d.place(parseOk(R"({ "stage": 1, "nodes": [ { "key": "x", "parts": [ { "type": "Transform" }, { "type": "RigidBody3D" },
            { "type": "HeightFieldCollider3D", "heights": [0, 0, 0, 0, 0, 0, 0, 0, 0] } ] } ] })"), rig.reg) && d.failures() == 0);
        const uint32_t f0 = rig.physics.stats().failures;
        rig.physics.flush();
        CHECK(rig.physics.stats().failures == f0 + 1);
    }
    reap();
    for (const char* bad : { R"([0, 0, 0, 0, 0, 0])", R"([0, 0, 0, 0])" }) {   // N×N 아님, N < 3
        String text2 = R"({ "stage": 1, "nodes": [ { "key": "x", "parts": [ { "type": "HeightFieldCollider3D", "heights": )";
        text2 += bad;
        text2 += " } ] } ] }";
        Stage d;
        d.place(stageOf(text2), rig.reg);
        CHECK(d.failures() == 1);
    }
    {
        Stage d;
        d.place(parseOk(R"({ "stage": 1, "nodes": [ { "key": "x", "parts": [ { "type": "HeightFieldCollider3D", "heights": [0, 0, 0, 0, 0, 0, 0, 0, 0], "scale": [1, 0, 1] } ] } ] })"), rig.reg);
        CHECK(d.failures() == 1);
    }
    reap();
}

/// 짓기 시간(수치만, 셋 중 최선): 장을 놓고 flush(우리 층의 정점 옮기기 + Jolt 짓기 + 몸 만들기)를 잼.
static void testBuildTimes(AssetManager& assets) {
#if defined(__SANITIZE_ADDRESS__)
    (void)assets;
    std::printf("  build times: skipped (ASan)\n");
#else
    auto measure = [&](const char* label, const char* stagePath, const StageRecord* record) {
        double best = 1e30;
        uint32_t failures = 0;
        for (int run = 0; run < 3; ++run) {
            Rig rig;
            Stage s;
            const bool placed = stagePath ? s.loadSync(assets, stagePath, rig.reg) : s.place(*record, rig.reg);
            CHECK(placed && s.failures() == 0);
            const yr::TimePoint t0 = yr::TimePoint::now();
            rig.physics.flush();
            const double ms = (yr::TimePoint::now() - t0).seconds() * 1e3;
            best = ms < best ? ms : best;
            failures += rig.physics.stats().failures;
            s.unload();
            reap();
        }
        CHECK(failures == 0);
        std::printf("  build %s: %.2f ms (best of 3)\n", label, best);
    };
    char path[64], label[64];
    for (uint32_t n : GRID_SIZES) {
        std::snprintf(path, sizeof path, "grid%u.yrstage", n);
        std::snprintf(label, sizeof label, "MeshShape %u triangles", 2 * n * n);
        measure(label, path, nullptr);
    }
    for (uint32_t n : HULL_SIZES) {
        std::snprintf(path, sizeof path, "hull%u.yrstage", n);
        std::snprintf(label, sizeof label, "convex hull %u vertices", (n + 1) * (n + 1));
        measure(label, path, nullptr);
    }
    for (uint32_t n : { 257u, 1025u }) {
        String text = R"({ "stage": 1, "nodes": [ { "key": "land", "parts": [ { "type": "HeightFieldCollider3D", "heights": [)";
        char num[32];
        for (uint32_t i = 0; i < n * n; ++i) {
            std::snprintf(num, sizeof num, i ? ", %.3f" : "%.3f", std::sin(float(i % n) * 0.11f) * std::cos(float(i / n) * 0.07f));
            text += num;
        }
        text += "] } ] } ] }";
        const StageRecord record = stageOf(text);
        std::snprintf(label, sizeof label, "height field %ux%u", n, n);
        measure(label, nullptr, &record);
    }
#endif
}

static void testMeshAndHeightField() {
    MemoryPack pack;
    pack.add(AssetType::MESH, "meshes/floor", floorAndTetra());
    pack.add(AssetType::STAGE, "mesh.yrstage", R"({ "stage": 1, "nodes": [
  { "key": "floor", "parts": [ { "type": "Transform" }, { "type": "MeshCollider3D", "mesh": "meshes/floor", "part": 0 } ] },
  { "key": "mirror", "parts": [ { "type": "Transform", "position": [10, 0, 0], "scale": [-1, 1, 1] }, { "type": "MeshCollider3D", "mesh": "meshes/floor", "part": 0 } ] },
  { "key": "big", "parts": [ { "type": "Transform", "position": [20, 1, 0], "scale": [2, 2, 2] }, { "type": "MeshCollider3D", "mesh": "meshes/floor", "part": 0 } ] },
  { "key": "lump", "parts": [ { "type": "Transform", "position": [30, 0, 0] }, { "type": "MeshCollider3D", "mesh": "meshes/floor", "convex": true } ] },
  { "key": "gem", "parts": [ { "type": "Transform", "position": [0, 2, 0] }, { "type": "RigidBody3D" }, { "type": "MeshCollider3D", "mesh": "meshes/floor", "part": 1 } ] }
] })");
    pack.add(AssetType::STAGE, "meshbad_lod.yrstage", R"({ "stage": 1, "nodes": [ { "key": "x", "parts": [ { "type": "MeshCollider3D", "mesh": "meshes/floor", "lod": 1 } ] } ] })");
    pack.add(AssetType::STAGE, "meshbad_part.yrstage", R"({ "stage": 1, "nodes": [ { "key": "x", "parts": [ { "type": "MeshCollider3D", "mesh": "meshes/floor", "part": 2 } ] } ] })");
    pack.add(AssetType::STAGE, "meshbad_missing.yrstage", R"({ "stage": 1, "nodes": [ { "key": "x", "parts": [ { "type": "MeshCollider3D", "mesh": "meshes/none" } ] } ] })");
#if !defined(__SANITIZE_ADDRESS__)
    char path[64], stagePath[64], text[256];
    for (uint32_t n : GRID_SIZES) {
        std::snprintf(path, sizeof path, "meshes/grid%u", n);
        pack.add(AssetType::MESH, path, gridMesh(n, 1.0f));
        std::snprintf(stagePath, sizeof stagePath, "grid%u.yrstage", n);
        std::snprintf(text, sizeof text, R"({ "stage": 1, "nodes": [ { "key": "g", "parts": [ { "type": "MeshCollider3D", "mesh": "%s" } ] } ] })", path);
        pack.add(AssetType::STAGE, stagePath, text);
    }
    for (uint32_t n : HULL_SIZES) {
        std::snprintf(path, sizeof path, "meshes/hull%u", n);
        pack.add(AssetType::MESH, path, gridMesh(n, 3.0f));
        std::snprintf(stagePath, sizeof stagePath, "hull%u.yrstage", n);
        std::snprintf(text, sizeof text, R"({ "stage": 1, "nodes": [ { "key": "g", "parts": [ { "type": "MeshCollider3D", "mesh": "%s", "convex": true } ] } ] })", path);
        pack.add(AssetType::STAGE, stagePath, text);
    }
#endif
    CHECK(pack.attach());
    AssetManager assets(2);
    assets.addLoader<StageRecord>();
    assets.addLoader<MeshAsset>();
    testMesh(assets);
    testHeightField();
    testBuildTimes(assets);
}

// ---------------------------------------------------------------- PJ4 한 방향 발판·내려 통과

static const char* ONEWAY = R"({ "stage": 1, "nodes": [ )" GROUND R"(,
    { "key": "plat", "parts": [ { "type": "Transform", "position": [0, 2, 0] }, { "type": "BoxCollider3D", "size": [6, 0.2, 6], "oneWay": [0, 1, 0] } ] },
    { "key": "drop", "parts": [ { "type": "Transform", "position": [-2, 4, 0] }, { "type": "RigidBody3D" }, { "type": "SphereCollider3D", "radius": 0.25 } ] },
    { "key": "rise", "parts": [ { "type": "Transform", "position": [0, 0.25, 0] }, { "type": "RigidBody3D", "linearVelocity": [0, 9, 0] },
                                { "type": "SphereCollider3D", "radius": 0.25 } ] },
    { "key": "bullet", "parts": [ { "type": "Transform", "position": [2, 12, 0] }, { "type": "RigidBody3D", "linearVelocity": [0, -30, 0], "bullet": true },
                                  { "type": "SphereCollider3D", "radius": 0.25 } ] },
    { "key": "crate", "parts": [ { "type": "Transform", "position": [2, 4, 2] }, { "type": "RigidBody3D" }, { "type": "BoxCollider3D", "size": [0.5, 0.5, 0.5] } ] },
    { "key": "flip", "parts": [ { "type": "Transform", "position": [10, 2, 0], "rotation": [1, 0, 0, 0] },
                                { "type": "BoxCollider3D", "size": [3, 0.2, 3], "oneWay": [0, 1, 0] } ] },
    { "key": "under", "parts": [ { "type": "Transform", "position": [10, 4, 0] }, { "type": "RigidBody3D" }, { "type": "SphereCollider3D", "radius": 0.25 } ] }
] })";

static void testOneWay() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(ONEWAY), rig.reg) && s.failures() == 0);
    rig.physics.flush();
    CHECK(near(collider<BoxCollider3D>(s, "flip")->material.oneWay.y, 1.0f, 0.0f));
    rig.steps(1);
    CHECK(nearV(collider<BoxCollider3D>(s, "plat")->rec->oneWayWorld, vec3(0, 1, 0), 1e-6f));
    CHECK(nearV(collider<BoxCollider3D>(s, "flip")->rec->oneWayWorld, vec3(0, -1, 0), 1e-6f));   // 노드가 X 둘레 180° — 아래를 봄
    float riseTop = 0.0f, crateLow = 10.0f;
    for (int i = 0; i < 299; ++i) {
        rig.physics.step();
        riseTop = gpos(t3(s, "rise")).y > riseTop ? gpos(t3(s, "rise")).y : riseTop;
        if (i >= 120) { crateLow = gpos(t3(s, "crate")).y < crateLow ? gpos(t3(s, "crate")).y : crateLow; }
    }
    const float drop = gpos(t3(s, "drop")).y, rise = gpos(t3(s, "rise")).y, bullet = gpos(t3(s, "bullet")).y, crate = gpos(t3(s, "crate")).y,
                under = gpos(t3(s, "under")).y;
    std::printf("  one-way: drop %.4f rise %.4f (top %.3f) bullet %.4f crate %.4f (low %.4f) under %.4f\n", drop, rise, riseTop, bullet, crate, crateLow, under);
    CHECK(near(drop, 2.35f, 0.03f));     // 위에서: 막음
    CHECK(near(rise, 2.35f, 0.03f) && riseTop > 2.4f);   // 아래에서 올라와 지나가 위에 내려앉음
    CHECK(near(bullet, 2.35f, 0.03f));   // 빠른 연속 충돌 몸도 위에서는 막음
    CHECK(near(crate, 2.35f, 0.03f) && crateLow > 2.3f);   // 얹힌 상자가 잠기지 않음(지난 스텝 끝 닿음은 깊이 면제)
    CHECK(near(under, 0.25f, 0.03f));    // 뒤집은 발판: 위에서 오면 지나감
    CHECK(rig.physics.stats().failures == 0 && rig.physics.stats().passPairs == 0);

    // 내려 통과: 짝이 생기고, 떨어진 뒤 풀림
    const Entity dropNode = s.find(StageKey("drop")), plat = s.find(StageKey("plat"));
    CHECK(rig.physics.passThrough(dropNode, plat));
    CHECK(rig.physics.passThrough(dropNode, plat) && rig.physics.stats().passPairs == 1);   // 이미 있음
    bool released = false;
    for (int i = 0; i < 120; ++i) {
        rig.physics.step();
        if (!released && rig.physics.stats().passPairs == 0) {
            released = true;
            CHECK(gpos(t3(s, "drop")).y < 1.9f - 0.25f + 0.05f);   // 경계 상자가 떨어진 뒤
        }
    }
    CHECK(released && near(gpos(t3(s, "drop")).y, 0.25f, 0.03f));
    CHECK(near(gpos(t3(s, "crate")).y, 2.35f, 0.03f));   // 다른 몸은 그대로
    CHECK(!rig.physics.passThrough(dropNode, s.find(StageKey("ground"))));   // oneWay 아님
    CHECK(!rig.physics.passThrough(plat, plat) && !rig.physics.passThrough(Entity(nullptr), plat));
    // 짝이 든 몸을 지우면 짝도 사라짐
    CHECK(rig.physics.passThrough(s.find(StageKey("crate")), plat) && rig.physics.stats().passPairs == 1);
    s.find(StageKey("crate")).removeComponent<RigidBody3D, NEVER, 0, Reap::MarkCompact>();
    reap();
    CHECK(rig.physics.stats().passPairs == 0);
    rig.steps(2);
    CHECK(rig.physics.stats().failures == 0);
}

// ---------------------------------------------------------------- PJ4 캐릭터

static CharacterController3D* hero(const Stage& s, const char* key) { return collider<CharacterController3D>(s, key); }

static const char* WALK = R"({ "stage": 1, "nodes": [ )" GROUND R"(,
    { "key": "hero", "parts": [ { "type": "Transform", "position": [0, 0, 0] }, { "type": "CharacterController3D" } ] },
    { "key": "step", "parts": [ { "type": "Transform", "position": [4.5, 0.15, 0] }, { "type": "BoxCollider3D", "size": [4, 0.3, 4] } ] },
    { "key": "walker", "parts": [ { "type": "Transform", "position": [0, 0, 10] }, { "type": "CharacterController3D" } ] },
    { "key": "wall", "parts": [ { "type": "Transform", "position": [3, 0.3, 10] }, { "type": "BoxCollider3D", "size": [1, 0.6, 4] } ] },
    { "key": "climber", "parts": [ { "type": "Transform", "position": [0, 0, -10] }, { "type": "CharacterController3D" } ] },
    { "key": "ramp", "parts": [ { "type": "Transform", "position": [5, 1.3, -10], "rotation": [0, 0, 0.25881905, 0.96592583] },
                                { "type": "BoxCollider3D", "size": [6, 0.2, 4] } ] },
    { "key": "sliper", "parts": [ { "type": "Transform", "position": [0, 0, -16] }, { "type": "CharacterController3D" } ] },
    { "key": "cliff", "parts": [ { "type": "Transform", "position": [4, 2.6, -16], "rotation": [0, 0, 0.5, 0.8660254] },
                                 { "type": "BoxCollider3D", "size": [6, 0.2, 4] } ] }
] })";

static void testCharacterWalk() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(WALK), rig.reg) && s.failures() == 0);
    CHECK(rig.physics.stats().characters == 4 && hero(s, "hero")->handle() == nullptr);
    rig.physics.flush();
    CharacterController3D* h = hero(s, "hero");
    CHECK(characterOf(*h) && !characterOf(*h)->GetInnerBodyID().IsInvalid());
    CHECK(rig.physics.stats().worldBodies == 5 + 4);   // 모양 다섯의 정적 몸 + 안쪽 몸 넷
    rig.steps(5);
    CHECK(h->groundState() == CharacterGround3D::ON_GROUND && h->onGround());
    CHECK(near(gpos(t3(s, "hero")).y, 0.0f, 0.02f) && nearV(h->groundNormal(), vec3(0, 1, 0), 1e-3f));
    // 안쪽 몸: 레이가 캐릭터를 봄(node·body 모두 캐릭터 노드)
    PhysicsHit3D hit;
    CHECK(rig.physics.rayCast(vec3(0, 5, 0), vec3(0, -5, 0), &hit));
    const Entity heroNode = s.find(StageKey("hero"));
    CHECK(hit.node == heroNode && hit.body == heroNode && near(hit.point.y, 1.8f, 0.02f));
    Array<PhysicsHit3D> hits;
    CHECK(rig.physics.overlapBounds(vec3(-0.1f, 0.5f, -0.1f), vec3(0.1f, 1.0f, 0.1f), &hits) == 1 && hits[0].node == heroNode && hits[0].body == heroNode);

    // 걷기 2 m/s → 계단(0.3) 오름, 벽(0.6) 막힘, 30° 경사 오름, 60° 경사 못 오름
    for (const char* k : { "hero", "walker", "climber", "sliper" }) { hero(s, k)->setWalk(vec3(2, 7, 0)); }
    CHECK(h->rec->walk.y == 0.0f);   // 수평만
    const Entity walker = s.find(StageKey("walker")), wall = s.find(StageKey("wall"));
    bool wallContact = false, steep = false;
    for (int i = 0; i < 120; ++i) {
        rig.physics.step();
        for (const PhysicsEvent3D& e : rig.physics.stepEvents()) {
            if (e.kind == PhysicsEvent3DKind::CONTACT_BEGIN && e.nodeA == walker && e.nodeB == wall) {
                wallContact = true;
                CHECK(e.validA && e.validB && e.bodyA == walker && detail::EntityInternal::isEmpty(e.bodyB) && near(e.normal.x, 1.0f, 1e-2f));
            }
        }
        steep = steep || hero(s, "sliper")->groundState() == CharacterGround3D::ON_STEEP_GROUND;
    }
    const vec3 a = gpos(t3(s, "hero")), b = gpos(t3(s, "walker")), c = gpos(t3(s, "climber")), d = gpos(t3(s, "sliper"));
    const vec3 hv = h->velocity();
    std::printf("  character walk: stairs (%.3f, %.3f) v (%.3f, %.3f, %.3f) wall x %.3f ramp (%.3f, %.3f) cliff (%.3f, %.3f) steep %d, bodies %u\n", a.x, a.y,
                hv.x, hv.y, hv.z, b.x, c.x, c.y, d.x, d.y, int(steep), rig.physics.stats().worldBodies);
    CHECK(a.x > 3.7f && near(a.y, 0.3f, 0.02f) && h->onGround());   // 계단을 올라서며 조금 늦음
    CHECK(b.x < 2.5f - 0.3f + 0.01f && b.x > 2.1f && wallContact);
    CHECK(c.y > 0.6f && hero(s, "climber")->onGround());
    CHECK(d.x < 2.5f && d.y < 0.6f);
    CHECK(near(hv.x, 2.0f, 0.05f) && near(hv.z, 0.0f, 1e-4f));
    // 게임이 옮김: 다음 스텝에 그 자리
    t3(s, "hero")->setGlobalPosition(vec3(-5, 0, 3));
    h->setWalk(vec3(0, 0, 0));
    rig.steps(3);
    CHECK(nearV(gpos(t3(s, "hero")), vec3(-5, 0, 3), 0.02f));
    CHECK(rig.physics.stats().failures == 0);
}

static const char* RIDE = R"({ "stage": 1, "nodes": [ )" GROUND R"(,
    { "key": "lift", "parts": [ { "type": "Transform", "position": [0, 0.1, 0] }, { "type": "RigidBody3D", "kind": "KINEMATIC" },
                                { "type": "BoxCollider3D", "size": [2, 0.2, 2] } ] },
    { "key": "rider", "parts": [ { "type": "Transform", "position": [0, 0.2, 0] }, { "type": "CharacterController3D" } ] },
    { "key": "jumper", "parts": [ { "type": "Transform", "position": [0, 0, -15] }, { "type": "CharacterController3D" } ] },
    { "key": "pusher", "parts": [ { "type": "Transform", "position": [0, 0, -10] }, { "type": "CharacterController3D" } ] },
    { "key": "crate", "parts": [ { "type": "Transform", "position": [1.2, 0.3, -10] }, { "type": "RigidBody3D" },
                                 { "type": "BoxCollider3D", "size": [0.6, 0.6, 0.6], "density": 20 } ] },
    { "key": "runner", "parts": [ { "type": "Transform", "position": [0, 0, -5] }, { "type": "CharacterController3D" } ] },
    { "key": "zone", "parts": [ { "type": "Transform", "position": [2, 1, -5] }, { "type": "BoxCollider3D", "size": [1, 2, 1], "sensor": true } ] },
    { "key": "leaper", "parts": [ { "type": "Transform", "position": [0, 0, 5] }, { "type": "CharacterController3D" } ] },
    { "key": "ledge", "parts": [ { "type": "Transform", "position": [0, 1, 5] }, { "type": "BoxCollider3D", "size": [2, 0.1, 2], "oneWay": [0, 1, 0] } ] },
    { "key": "left", "parts": [ { "type": "Transform", "position": [0, 0, 10] }, { "type": "CharacterController3D" } ] },
    { "key": "right", "parts": [ { "type": "Transform", "position": [2, 0, 10] }, { "type": "CharacterController3D" } ] }
] })";

static void testCharacterRide() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(RIDE), rig.reg) && s.failures() == 0);
    rig.steps(5);
    // 실려 가기: 키네마틱 발판을 게임이 +Z 로 1 m/s
    Transform3D<>* lift = t3(s, "lift");
    hero(s, "pusher")->setWalk(vec3(1, 0, 0));
    hero(s, "runner")->setWalk(vec3(2, 0, 0));
    hero(s, "left")->setWalk(vec3(1, 0, 0));
    hero(s, "right")->setWalk(vec3(-1, 0, 0));
    hero(s, "jumper")->jump(5.0f);
    hero(s, "leaper")->jump(6.0f);
    const Entity runner = s.find(StageKey("runner")), zone = s.find(StageKey("zone")), left = s.find(StageKey("left")), right = s.find(StageKey("right"));
    float top = 0.0f;
    int sensorBegins = 0, sensorEnds = 0, pairBegins = 0, zoneContacts = 0;
    for (int i = 0; i < 60; ++i) {
        lift->setGlobalPosition(vec3(0, 0.1f, float(i + 1) / 60.0f));
        rig.physics.step();
        top = gpos(t3(s, "jumper")).y > top ? gpos(t3(s, "jumper")).y : top;
        for (const PhysicsEvent3D& e : rig.physics.stepEvents()) {
            if (e.kind == PhysicsEvent3DKind::SENSOR_BEGIN && e.nodeA == zone) {
                ++sensorBegins;
                CHECK(e.nodeB == runner && e.bodyB == runner && e.validB);
            }
            if (e.kind == PhysicsEvent3DKind::SENSOR_END && e.nodeA == zone) { ++sensorEnds; }
            if ((e.kind == PhysicsEvent3DKind::CONTACT_BEGIN || e.kind == PhysicsEvent3DKind::HIT) && (e.nodeA == zone || e.nodeB == zone)) { ++zoneContacts; }
            if (e.kind == PhysicsEvent3DKind::CONTACT_BEGIN && ((e.nodeA == left && e.nodeB == right) || (e.nodeA == right && e.nodeB == left))) { ++pairBegins; }
        }
    }
    const vec3 r = gpos(t3(s, "rider"));
    std::printf("  character ride: rider (%.4f, %.4f, %.4f) ground v z %.3f, jump top %.4f\n", r.x, r.y, r.z, hero(s, "rider")->groundVelocity().z, top);
    CHECK(near(r.z, 1.0f, 0.05f) && near(r.y, 0.2f, 0.02f) && near(hero(s, "rider")->groundVelocity().z, 1.0f, 0.02f));
    CHECK(near(top, 5.0f * 5.0f / (2.0f * 9.81f) - 5.0f / 120.0f, 0.01f));   // 스텝 앞에 중력 한 번 — 고른 셈의 v²/2g − v·dt/2
    for (int i = 0; i < 60; ++i) {
        rig.physics.step();
        for (const PhysicsEvent3D& e : rig.physics.stepEvents()) {
            if (e.kind == PhysicsEvent3DKind::SENSOR_BEGIN && e.nodeA == zone) { ++sensorBegins; }
            if (e.kind == PhysicsEvent3DKind::SENSOR_END && e.nodeA == zone) { ++sensorEnds; }
            if (e.kind == PhysicsEvent3DKind::CONTACT_BEGIN && ((e.nodeA == left && e.nodeB == right) || (e.nodeA == right && e.nodeB == left))) { ++pairBegins; }
        }
    }
    const float crateX = gpos(t3(s, "crate")).x, lx = gpos(t3(s, "left")).x, rx = gpos(t3(s, "right")).x;
    const vec3 lp = gpos(t3(s, "leaper"));
    std::printf("  character ride: crate x %.4f runner x %.3f sensor %d/%d pair (%.3f, %.3f) begins %d leaper (%.3f, %.4f)\n", crateX, gpos(t3(s, "runner")).x,
                sensorBegins, sensorEnds, lx, rx, pairBegins, lp.x, lp.y);
    CHECK(crateX > 1.5f && hero(s, "jumper")->onGround());   // 가벼운 상자를 밂, 점프한 캐릭터는 내려옴
    CHECK(sensorBegins == 1 && sensorEnds == 1 && zoneContacts == 0 && near(gpos(t3(s, "runner")).x, 4.0f, 0.1f));   // 센서는 막지 않음
    CHECK(rx - lx > 0.55f && pairBegins == 1);   // 캐릭터끼리 막힘, 이벤트 하나
    // 한 방향 발판: 아래에서 뛰어 올라 위에 섬 → 내려 통과
    CHECK(near(lp.y, 1.05f, 0.02f) && hero(s, "leaper")->onGround());
    const Entity leaper = s.find(StageKey("leaper")), ledge = s.find(StageKey("ledge"));
    CHECK(rig.physics.passThrough(leaper, ledge) && rig.physics.stats().passPairs == 1);
    rig.steps(60);
    CHECK(near(gpos(t3(s, "leaper")).y, 0.0f, 0.02f) && rig.physics.stats().passPairs == 1);   // 키 1.8 m 가 발판(1 m)을 가로질러 짝이 남음
    hero(s, "leaper")->setWalk(vec3(2, 0, 0));
    rig.steps(60);
    CHECK(gpos(t3(s, "leaper")).x > 1.5f && rig.physics.stats().passPairs == 0);   // 발판 밖으로 나가면 풀림
    // 지우면 짝·이벤트 쪽 정리
    CHECK(rig.physics.passThrough(leaper, ledge) && rig.physics.stats().passPairs == 1);
    leaper.removeComponent<CharacterController3D, NEVER, 0, Reap::MarkCompact>();
    reap();
    CHECK(rig.physics.stats().passPairs == 0 && rig.physics.stats().characters == 6);
    rig.steps(2);
    CHECK(rig.physics.stats().failures == 0);
}

static void testCharacterErrors() {
    Rig rig;
    const char* bads[] = {
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "Transform" }, { "type": "CharacterController3D", "radius": 0 } ] } ] })",
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "Transform" }, { "type": "CharacterController3D", "maxSlope": 90 } ] } ] })",
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "Transform" }, { "type": "CharacterController3D", "mass": 0 } ] } ] })",
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "Transform" }, { "type": "CharacterController3D" }, { "type": "BoxCollider3D" } ] } ] })",
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "Transform" }, { "type": "RigidBody3D" }, { "type": "CharacterController3D" } ] } ] })",
    };
    for (const char* text : bads) {
        Stage s;
        s.place(parseOk(text), rig.reg);
        CHECK(s.failures() > 0);
    }
}

/// 같은 입력이면 캐릭터 자세가 비트로 같음(걷기·점프·발판).
static uint64_t characterRun() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(RIDE), rig.reg) && s.failures() == 0);
    uint64_t hash = 1469598103934665603ull;
    for (int i = 0; i < 120; ++i) {
        t3(s, "lift")->setGlobalPosition(vec3(0, 0.1f, float(i) / 60.0f));
        if (i == 10) { hero(s, "jumper")->jump(5.0f); }
        hero(s, "pusher")->setWalk(vec3(1, 0, float(i % 7) * 0.1f));
        rig.physics.step();
        for (const char* k : { "rider", "jumper", "pusher", "crate", "left", "right" }) {
            const vec3 p = gpos(t3(s, k));
            uint32_t bits[3];
            std::memcpy(bits, &p, sizeof bits);
            for (uint32_t b : bits) { hash = (hash ^ b) * 1099511628211ull; }
        }
    }
    return hash;
}

static void testCharacterDeterminism() {
    const uint64_t a = characterRun(), b = characterRun();
    std::printf("  character determinism: %016llx %016llx\n", (unsigned long long)a, (unsigned long long)b);
    CHECK(a == b);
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
    testMeshAndHeightField();
    testOneWay();
    testCharacterWalk();
    testCharacterRide();
    testCharacterErrors();
    testCharacterDeterminism();
    reap();
    *checks = g_checks;
    return g_failed;
}
