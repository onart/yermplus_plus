// 2D 물리 맥락(spec-52 PH2) CPU 단위 시험. tests/unit/physics2d/build.bat 이 Box2D 소스와 함께 짓습니다.
//   단위(길이 단위 잠금·중력 기본), 놓기·떨어져 내려앉기, 동기화 셋(동적 물리 → Transform2D·부모 밑 동적, 키네마틱 Transform2D → 목표,
//   정적 옮김), 조상 몸 찾기(Transform2D 사슬)·조상 없는 모양의 정적 몸, 스케일 바뀜 다시 만들기, 모양 다섯(체인 한 면 포함),
//   이벤트(접촉 시작·hit·센서 들어옴/나감, 두 보기, 지운 모양 무효), 질의(레이·모든 레이·겹침·경계·모양 던지기·걸러내기),
//   칸 오류, 같은 입력 두 번 자세·이벤트 해시, 스텝 작업(Updator)·tick 누적 비움·편집 표식, 디버그 그리기 켜고 끄기.
//   PH3 발판: oneWay(위에서 내려앉음·빠른 낙하·아래서 뚫고 올라와 얹힘·옆 통과·돌린 발판·키네마틱 발판에 실려 감·체인 조각 사전 풀이),
//   재활용 끔 표시, passThrough(내려 떨어져 아래 바닥에 닿음·짝 풀림·거절·지울 때 짝 사라짐), tangentSpeed(컨베이어 양방향).
// GPU 가 없으므로 그래픽스 앞면은 tests/unit/stage 의 가짜(fake_gfx·fake_sprite·fake_draw2d)를 씁니다.

#include "../../../src/physics/yr_physics_world2d_box2d.h"
#include "../../../src/scene/yr_stage_scene2d.h"
#include "../../../src/core/yr_update.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace yr;

namespace yr {
    extern int g_fake2dCreated;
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

static Transform2D<>* t2(const Stage& s, const char* key) {
    const auto t = s.find(StageKey(key)).getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
    return t ? t->transform : nullptr;
}
static RigidBody2D* body(const Stage& s, const char* key) {
    const auto b = s.find(StageKey(key)).getComponent<RigidBody2D, NEVER, 0, Reap::MarkCompact>();
    return b ? b.operator->() : nullptr;
}
template<class C> static C* collider(const Stage& s, const char* key) {
    const auto c = s.find(StageKey(key)).getComponent<C, NEVER, 0, Reap::MarkCompact>();
    return c ? c.operator->() : nullptr;
}
static vec2 globalPos(const Transform2D<>* t) {
    const cmat3 m = t->getGlobalTransform();
    return vec2(m._13, m._23);
}
static float globalAngle(const Transform2D<>* t) {
    const cmat3 m = t->getGlobalTransform();
    return std::atan2(m._21, m._11);
}
static bool near(float a, float b, float tol) { return std::fabs(a - b) <= tol; }

/// 같은 등록표에 2D 맥락(Transform2D)과 물리 맥락.
struct Rig {
    StageScene2DContext ctx2{ nullptr, nullptr };
    PhysicsWorld2D physics;
    StageRegistry reg;
    Rig() {
        CHECK(ctx2.registerParts(reg));
        CHECK(physics.registerParts(reg));
        physics.setRunning(false);   // 시험은 step() 을 직접 부름(Updator 길은 testUpdator)
    }
};

// ---------------------------------------------------------------- 단위

static void testUnits() {
    CHECK(PhysicsWorld2D::pixelsPerMeter() == 32.0f);
    CHECK(!PhysicsWorld2D::setPixelsPerMeter(0.0f));
    CHECK(!PhysicsWorld2D::setPixelsPerMeter(-1.0f));
    CHECK(!PhysicsWorld2D::setPixelsPerMeter(NAN));
    CHECK(PhysicsWorld2D::setPixelsPerMeter(32.0f));   // 첫 월드 전이라 받음
    {
        PhysicsWorld2D w;
        CHECK(!PhysicsWorld2D::setPixelsPerMeter(40.0f));   // 첫 월드 뒤 잠김
        CHECK(PhysicsWorld2D::pixelsPerMeter() == 32.0f);
        CHECK(b2GetLengthUnitsPerMeter() == 32.0f);
        CHECK(w.gravity().x == 0.0f && near(w.gravity().y, 9.8f * 32.0f, 1e-3f));   // y 아래가 양수
        CHECK(w.stepPeriod().nanoseconds() == 16'667'000 && w.substeps() == 4 && w.running());
        CHECK(!w.setStepPeriod(Duration::zero()) && !w.setSubsteps(0) && !w.setHitEventThreshold(-1.0f));
        CHECK(w.handle() != 0 && b2World_IsValid(worldIdOf(w)));
    }
}

// ---------------------------------------------------------------- 떨어져 내려앉기·이벤트

static const char* DROP = R"({ "stage": 1, "nodes": [
    { "key": "ground", "parts": [ { "type": "Transform2D", "position": [0, 200] }, { "type": "BoxCollider2D", "size": [400, 20] } ] },
    { "key": "ball", "parts": [ { "type": "Transform2D", "position": [0, 0] }, { "type": "RigidBody2D" },
                                { "type": "CircleCollider2D", "radius": 10, "hitEvents": true } ] }
] })";

static void testDrop() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(DROP), rig.reg) && s.failures() == 0);
    CHECK(rig.physics.stats().pending == 3 && rig.physics.stats().bodies == 1 && rig.physics.stats().shapes == 2);   // 대기 = 몸 + 모양
    CHECK(body(s, "ball")->handle() == 0);   // 다음 스텝 앞(flush)에 만듦
    rig.physics.flush();
    CHECK(rig.physics.stats().pending == 0);
    const b2BodyId ball = bodyIdOf(*body(s, "ball"));
    CHECK(b2Body_IsValid(ball) && b2Body_GetType(ball) == b2_dynamicBody);
    const b2ShapeId groundShape = shapeIdOf(*collider<BoxCollider2D>(s, "ground"));
    CHECK(b2Shape_IsValid(groundShape) && b2Body_GetType(b2Shape_GetBody(groundShape)) == b2_staticBody);   // 조상 몸 없음 → 자기 정적 몸

    bool begun = false, hit = false;
    const Entity groundNode = s.find(StageKey("ground")), ballNode = s.find(StageKey("ball"));
    for (int i = 0; i < 120; ++i) {
        rig.physics.step();
        for (const PhysicsEvent2D& e : rig.physics.stepEvents()) {
            CHECK(e.step == rig.physics.stats().steps);
            const bool pair = (e.nodeA == groundNode && e.nodeB == ballNode) || (e.nodeA == ballNode && e.nodeB == groundNode);
            if (e.kind == PhysicsEvent2DKind::CONTACT_BEGIN && pair) {
                begun = true;
                CHECK(e.validA && e.validB && e.bodyA != e.bodyB);
                CHECK(near(std::fabs(e.normal.y), 1.0f, 1e-3f) && near(e.point.y, 190.0f, 1.0f));
            }
            if (e.kind == PhysicsEvent2DKind::HIT && pair) {
                hit = true;
                CHECK(e.strength > 32.0f);   // 문턱(1 m/s = 32 px/s) 넘음
            }
        }
    }
    CHECK(begun && hit);
    CHECK(rig.physics.tickEvents().size() >= 2);   // tick 누적(Updator 를 돌리지 않아 비우지 않음)
    rig.physics.clearTickEvents();
    CHECK(rig.physics.tickEvents().empty());
    // 내려앉음: 바닥 윗면 190 − 반지름 10
    const Transform2D<>* bt = t2(s, "ball");
    CHECK(near(globalPos(bt).y, 180.0f, 0.5f) && near(globalPos(bt).x, 0.0f, 1e-3f));
    CHECK(near(b2Body_GetPosition(ball).y, globalPos(bt).y, 1e-4f));
    CHECK(rig.physics.stats().steps == 120 && rig.physics.stats().failures == 0);
}

// ---------------------------------------------------------------- 동기화 셋

static const char* SYNC = R"({ "stage": 1, "nodes": [
    { "key": "lift", "parts": [ { "type": "Transform2D", "position": [0, 100] }, { "type": "RigidBody2D", "kind": "KINEMATIC" },
                                { "type": "BoxCollider2D", "size": [64, 8] } ] },
    { "key": "wall", "parts": [ { "type": "Transform2D", "position": [300, 0] }, { "type": "RigidBody2D", "kind": "STATIC" },
                                { "type": "BoxCollider2D", "size": [8, 64] } ] },
    { "key": "arm", "parts": [ { "type": "Transform2D", "position": [-300, 0], "rotation": 0.5, "scale": [2, 2] } ], "children": [
        { "key": "rock", "parts": [ { "type": "Transform2D", "position": [10, 0] }, { "type": "RigidBody2D", "gravityScale": 0,
                                    "linearVelocity": [30, 0], "angularVelocity": 1 },
                                    { "type": "CircleCollider2D", "radius": 4 } ] }
    ] }
] })";

static void testSync() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(SYNC), rig.reg) && s.failures() == 0);
    rig.physics.flush();
    const b2BodyId lift = bodyIdOf(*body(s, "lift")), wall = bodyIdOf(*body(s, "wall")), rock = bodyIdOf(*body(s, "rock"));
    CHECK(b2Body_GetType(lift) == b2_kinematicBody && b2Body_GetType(wall) == b2_staticBody && b2Body_GetType(rock) == b2_dynamicBody);
    // 부모(회전 0.5·스케일 2) 밑 동적 몸: 처음 자세는 전역
    Transform2D<>* rt = t2(s, "rock");
    CHECK(near(b2Body_GetPosition(rock).x, globalPos(rt).x, 1e-3f) && near(b2Body_GetPosition(rock).y, globalPos(rt).y, 1e-3f));
    CHECK(near(b2Body_GetRotation(rock).c, std::cos(0.5f), 1e-6f) && near(b2Body_GetRotation(rock).s, std::sin(0.5f), 1e-6f));   // b2Rot_GetAngle 은 근사 atan

    Transform2D<>* lt = t2(s, "lift");
    Transform2D<>* wt = t2(s, "wall");
    for (int i = 1; i <= 10; ++i) {
        lt->setLocalPosition(vec2(float(i) * 4.0f, 100.0f));   // 키네마틱: Transform2D → 목표
        if (i == 5) { wt->setLocalPosition(vec2(320, 0)); }    // 정적: 옮기면 따라감
        rig.physics.step();
        CHECK(near(b2Body_GetPosition(lift).x, float(i) * 4.0f, 1e-3f) && near(b2Body_GetPosition(lift).y, 100.0f, 1e-3f));
        // 동적: 물리 → Transform2D 전역(부모 링크는 그대로)
        CHECK(near(globalPos(rt).x, b2Body_GetPosition(rock).x, 1e-3f) && near(globalPos(rt).y, b2Body_GetPosition(rock).y, 1e-3f));
        CHECK(near(globalAngle(rt), b2Rot_GetAngle(b2Body_GetRotation(rock)), 1e-4f));
    }
    CHECK(near(b2Body_GetLinearVelocity(lift).x, 4.0f / float(rig.physics.stepPeriod().seconds()), 0.5f));   // 목표 속도
    CHECK(b2Body_GetPosition(wall).x == 320.0f);
    CHECK(t2(s, "arm")->getLocalPosition().x == -300.0f);   // 부모는 건드리지 않음
    CHECK(rt->hasParent());
    CHECK(b2Body_GetPosition(rock).x > globalPos(t2(s, "arm")).x + 20.0f);   // 30 px/s 로 움직임(10 스텝 = 5 px 더)
}

// ---------------------------------------------------------------- 조상 몸·스케일·모양 다섯

static const char* SHAPES = R"({ "stage": 1, "nodes": [
    { "key": "car", "parts": [ { "type": "Transform2D", "position": [100, 0] }, { "type": "RigidBody2D", "gravityScale": 0 },
                               { "type": "BoxCollider2D", "size": [20, 10] } ], "children": [
        { "key": "mid", "parts": [ { "type": "Transform2D", "position": [5, 0] } ], "children": [
            { "key": "wheel", "parts": [ { "type": "Transform2D", "position": [5, 0] }, { "type": "CircleCollider2D", "radius": 4 } ] },
            { "key": "pill", "parts": [ { "type": "Transform2D" }, { "type": "CapsuleCollider2D", "center1": [0, -6], "center2": [0, 6], "radius": 2 } ] }
        ] }
    ] },
    { "key": "big", "parts": [ { "type": "Transform2D", "position": [0, 300], "scale": [2, 1] }, { "type": "BoxCollider2D", "size": [100, 10] } ] },
    { "key": "tri", "parts": [ { "type": "Transform2D", "position": [-100, 300] },
                               { "type": "PolygonCollider2D", "points": [[0, -10], [10, 10], [-10, 10]], "radius": 1 } ] },
    { "key": "rail", "parts": [ { "type": "ChainCollider2D", "points": [[-500, 150], [-400, 150], [-300, 150]] } ] },
    { "key": "bare", "parts": [ { "type": "RigidBody2D", "kind": "STATIC" }, { "type": "CircleCollider2D", "center": [7, 8], "radius": 3 } ] }
] })";

static void testShapes() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(SHAPES), rig.reg) && s.failures() == 0);
    rig.physics.flush();
    CHECK(rig.physics.stats().failures == 0);
    const b2BodyId car = bodyIdOf(*body(s, "car"));
    // Transform2D 사슬의 가장 가까운 조상 몸(중간 노드에 몸 없음)
    const b2ShapeId wheel = shapeIdOf(*collider<CircleCollider2D>(s, "wheel"));
    CHECK(b2Shape_IsValid(wheel) && B2_ID_EQUALS(b2Shape_GetBody(wheel), car));
    CHECK(near(b2Shape_GetCircle(wheel).center.x, 10.0f, 1e-4f) && near(b2Shape_GetCircle(wheel).center.y, 0.0f, 1e-4f));
    const b2ShapeId pill = shapeIdOf(*collider<CapsuleCollider2D>(s, "pill"));
    CHECK(B2_ID_EQUALS(b2Shape_GetBody(pill), car) && b2Shape_GetType(pill) == b2_capsuleShape);
    CHECK(near(b2Shape_GetCapsule(pill).center1.x, 5.0f, 1e-4f) && near(b2Shape_GetCapsule(pill).center1.y, -6.0f, 1e-4f));
    CHECK(b2Body_GetShapeCount(car) == 3);
    // Transform2D 없는 노드의 모양은 같은 노드의 몸에(원점, 월드 좌표)
    const b2ShapeId bare = shapeIdOf(*collider<CircleCollider2D>(s, "bare"));
    CHECK(B2_ID_EQUALS(b2Shape_GetBody(bare), bodyIdOf(*body(s, "bare"))) && b2Shape_GetCircle(bare).center.x == 7.0f);
    // 스케일: 상자 너비 100 × 2
    const b2ShapeId big = shapeIdOf(*collider<BoxCollider2D>(s, "big"));
    float maxX = 0.0f;
    for (int i = 0; i < b2Shape_GetPolygon(big).count; ++i) { maxX = std::fmax(maxX, b2Shape_GetPolygon(big).vertices[i].x); }
    CHECK(near(maxX, 100.0f, 1e-3f));
    // 다각형·체인
    const b2ShapeId tri = shapeIdOf(*collider<PolygonCollider2D>(s, "tri"));
    CHECK(b2Shape_GetType(tri) == b2_polygonShape && b2Shape_GetPolygon(tri).count == 3 && b2Shape_GetPolygon(tri).radius == 1.0f);
    const b2ChainId rail = chainIdOf(*collider<ChainCollider2D>(s, "rail"));
    CHECK(b2Chain_IsValid(rail) && b2Chain_GetSegmentCount(rail) == 2);

    // 스케일을 바꾸면 다음 스텝 앞에서 다시 만듦(핸들이 바뀜, 너비 100)
    const uint64_t before = collider<BoxCollider2D>(s, "big")->handle();
    t2(s, "big")->setLocalScale(vec2(1, 1));
    rig.physics.step();
    const uint64_t after = collider<BoxCollider2D>(s, "big")->handle();
    CHECK(after != 0 && after != before && !b2Shape_IsValid(shapeIdOf(before)));
    maxX = 0.0f;
    for (int i = 0; i < b2Shape_GetPolygon(shapeIdOf(after)).count; ++i) { maxX = std::fmax(maxX, b2Shape_GetPolygon(shapeIdOf(after)).vertices[i].x); }
    CHECK(near(maxX, 50.0f, 1e-3f));
    // 위치만 옮기면 다시 만들지 않음(자기 정적 몸을 옮김)
    t2(s, "big")->setLocalPosition(vec2(10, 300));
    rig.physics.step();
    CHECK(collider<BoxCollider2D>(s, "big")->handle() == after);
    CHECK(b2Body_GetPosition(b2Shape_GetBody(shapeIdOf(after))).x == 10.0f);
    // 몸이 돌아도(동적 몸이 쓴 Transform2D) 자식 모양은 다시 만들지 않음
    const uint64_t wheelBefore = collider<CircleCollider2D>(s, "wheel")->handle();
    b2Body_SetAngularVelocity(car, 3.0f);
    for (int i = 0; i < 30; ++i) { rig.physics.step(); }
    CHECK(collider<CircleCollider2D>(s, "wheel")->handle() == wheelBefore);
    CHECK(rig.physics.stats().failures == 0);
}

// ---------------------------------------------------------------- 체인 한 면

static void testChainOneSided() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [
        { "key": "floor", "parts": [ { "type": "ChainCollider2D", "points": [[-200, 150], [0, 150], [200, 150]] } ] },
        { "key": "ball", "parts": [ { "type": "Transform2D", "position": [0, 100] }, { "type": "RigidBody2D" }, { "type": "CircleCollider2D", "radius": 10 } ] },
        { "key": "under", "parts": [ { "type": "Transform2D", "position": [50, 170] }, { "type": "RigidBody2D", "gravityScale": -1 },
                                     { "type": "CircleCollider2D", "radius": 5 } ] }
    ] })"), rig.reg) && s.failures() == 0);
    for (int i = 0; i < 120; ++i) { rig.physics.step(); }
    CHECK(near(globalPos(t2(s, "ball")).y, 140.0f, 0.5f));   // 위에서 오면 막힘(감김 오른쪽 법선 = 화면 위)
    CHECK(globalPos(t2(s, "under")).y < 100.0f);              // 아래에서 오면 지나감
}

// ---------------------------------------------------------------- 센서

static const char* SENSOR = R"({ "stage": 1, "nodes": [
    { "key": "zone", "parts": [ { "type": "Transform2D", "position": [0, 100] }, { "type": "CircleCollider2D", "radius": 20, "sensor": true } ] },
    { "key": "ball", "parts": [ { "type": "Transform2D", "position": [0, 0] }, { "type": "RigidBody2D" },
                                { "type": "CircleCollider2D", "radius": 4 } ] },
    { "key": "ghost", "parts": [ { "type": "Transform2D", "position": [5, 0] }, { "type": "RigidBody2D" },
                                 { "type": "CircleCollider2D", "radius": 4, "sensorEvents": false, "category": 2, "mask": 2 } ] }
] })";

static void testSensor() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(SENSOR), rig.reg) && s.failures() == 0);
    const Entity zone = s.find(StageKey("zone")), ball = s.find(StageKey("ball")), ghost = s.find(StageKey("ghost"));
    int begins = 0, ends = 0, ghostEvents = 0, contacts = 0;
    for (int i = 0; i < 90; ++i) {
        rig.physics.step();
        for (const PhysicsEvent2D& e : rig.physics.stepEvents()) {
            if (e.kind == PhysicsEvent2DKind::SENSOR_BEGIN && e.nodeA == zone && e.nodeB == ball) { ++begins; }
            if (e.kind == PhysicsEvent2DKind::SENSOR_END && e.nodeA == zone && e.nodeB == ball) { ++ends; }
            if (e.nodeA == ghost || e.nodeB == ghost) { ++ghostEvents; }
            if (e.kind == PhysicsEvent2DKind::CONTACT_BEGIN) { ++contacts; }
        }
    }
    CHECK(begins == 1 && ends == 1);   // 지나감(밀어내지 않음)
    CHECK(ghostEvents == 0);           // sensorEvents 끔 → 센서가 못 봄, mask 2 는 공(category 1)을 받지 않아 부딪히지 않음
    CHECK(contacts == 0);
    CHECK(globalPos(t2(s, "ball")).y > 200.0f);
}

// ---------------------------------------------------------------- 지운 모양 무효

static void testInvalidate() {
    Rig rig;
    Stage ground, ball;
    CHECK(ground.place(parseOk(R"({ "stage": 1, "nodes": [
        { "key": "ground", "parts": [ { "type": "Transform2D", "position": [0, 30] }, { "type": "BoxCollider2D", "size": [100, 10] } ] } ] })"), rig.reg));
    CHECK(ball.place(parseOk(R"({ "stage": 1, "nodes": [
        { "key": "ball", "parts": [ { "type": "Transform2D" }, { "type": "RigidBody2D" }, { "type": "CircleCollider2D", "radius": 10 } ] } ] })"), rig.reg));
    const Entity ballNode = ball.find(StageKey("ball"));
    size_t at = 0;
    for (int i = 0; i < 60 && rig.physics.stepEvents().empty(); ++i) { rig.physics.step(); }
    CHECK(!rig.physics.stepEvents().empty());
    bool found = false;
    for (size_t i = 0; i < rig.physics.stepEvents().size(); ++i) {
        const PhysicsEvent2D& e = rig.physics.stepEvents()[i];
        if (e.kind == PhysicsEvent2DKind::CONTACT_BEGIN && (e.nodeA == ballNode || e.nodeB == ballNode)) { found = true; at = i; }
    }
    CHECK(found);
    const bool ballIsA = rig.physics.stepEvents()[at].nodeA == ballNode;
    ball.unload();
    reap();   // 부품이 수거되며 레코드가 모양을 지우고 이벤트를 무효로
    const PhysicsEvent2D& e = rig.physics.stepEvents()[at];
    CHECK(ballIsA ? (!e.validA && e.validB && detail::EntityInternal::isEmpty(e.nodeA)) : (!e.validB && e.validA && detail::EntityInternal::isEmpty(e.nodeB)));
    CHECK(rig.physics.stats().bodies == 0 && rig.physics.stats().shapes == 1);
    rig.physics.step();   // 지운 뒤 스텝: 끝 이벤트의 공 쪽은 무효(Box2D 가 지울 때 낸 것)
    for (const PhysicsEvent2D& x : rig.physics.stepEvents()) {
        if (x.kind == PhysicsEvent2DKind::CONTACT_END) { CHECK(!(x.validA && x.validB)); }
    }
}

// ---------------------------------------------------------------- 질의

static void testQueries() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [
        { "key": "ground", "parts": [ { "type": "Transform2D", "position": [0, 200] }, { "type": "BoxCollider2D", "size": [400, 20], "category": 2 } ] },
        { "key": "ball", "parts": [ { "type": "Transform2D", "position": [0, 0] }, { "type": "RigidBody2D" }, { "type": "CircleCollider2D", "radius": 10 } ] }
    ] })"), rig.reg) && s.failures() == 0);
    const Entity groundNode = s.find(StageKey("ground")), ballNode = s.find(StageKey("ball"));
    PhysicsHit2D h;
    // 질의가 앞에서 flush(놓은 뒤 스텝 전에도 보임)
    CHECK(rig.physics.rayCast(vec2(0, -50), vec2(0, 400), &h));
    CHECK(h.node == ballNode && h.body == ballNode && near(h.point.y, -10.0f, 1e-3f) && near(h.normal.y, -1.0f, 1e-4f));
    CHECK(near(h.fraction, 40.0f / 450.0f, 1e-5f));
    Array<PhysicsHit2D> all;
    CHECK(rig.physics.rayCastAll(vec2(0, -50), vec2(0, 400), &all) == 2);
    CHECK(all[0].node == ballNode && all[1].node == groundNode && near(all[1].point.y, 190.0f, 1e-3f));
    CHECK(detail::EntityInternal::isEmpty(all[1].body));   // 자기 정적 몸
    // 걸러내기: 바닥 category 2 를 빼면 공만
    PhysicsQueryFilter2D noGround;
    noGround.mask = ~2u;
    CHECK(rig.physics.rayCastAll(vec2(0, -50), vec2(0, 400), &all, noGround) == 1 && all[0].node == ballNode);
    CHECK(!rig.physics.rayCast(vec2(100, -50), vec2(100, 400), &h, noGround));
    // 겹침(정확)·경계(넓은 단계)
    CHECK(rig.physics.overlapCircle(vec2(0, 200), 5, &all) == 1 && all[0].node == groundNode);
    CHECK(rig.physics.overlapCircle(vec2(0, 100), 5, &all) == 0);
    const vec2 box[4] = { vec2(-5, -5), vec2(5, -5), vec2(5, 205), vec2(-5, 205) };
    CHECK(rig.physics.overlap(box, 4, 0.0f, &all) == 2 && all[0].shape < all[1].shape);   // 모양 id 차례
    CHECK(rig.physics.overlapBounds(vec2(-1, -1), vec2(1, 1), &all) == 1 && all[0].node == ballNode);
    CHECK(rig.physics.overlap(box, 9, 0.0f, &all) == 0);   // 점 9 개는 거절
    // 모양 던지기: 반지름 5 원을 아래로
    const vec2 c(100, -50);
    CHECK(rig.physics.shapeCast(&c, 1, 5.0f, vec2(0, 450), &h));
    CHECK(h.node == groundNode && near(h.point.y, 190.0f, 0.1f) && near(h.fraction, (190.0f - 5.0f + 50.0f) / 450.0f, 1e-3f));
}

// ---------------------------------------------------------------- 칸 오류

static void testErrors() {
    Rig rig;
    const char* bad[] = {
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "CircleCollider2D", "radius": 0 } ] } ] })",
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "CapsuleCollider2D", "radius": -1 } ] } ] })",
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "BoxCollider2D", "size": [0, 5] } ] } ] })",
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "PolygonCollider2D", "points": [[0, 0], [1, 0]] } ] } ] })",
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "ChainCollider2D", "points": [[0, 0]] } ] } ] })",
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "ChainCollider2D", "points": [[0, 0], [9, 0]], "loop": true } ] } ] })",
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "CircleCollider2D", "friction": -1 } ] } ] })",
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "RigidBody2D", "linearDamping": -1 } ] } ] })",
        R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "CircleCollider2D" }, { "type": "BoxCollider2D" } ] } ] })",
    };
    for (const char* text : bad) {
        Stage s;
        s.place(parseOk(text), rig.reg);
        CHECK(s.failures() >= 1 && s.lastReason() == Stage::Reason::BAD_VALUE);
    }
    rig.physics.flush();
    CHECK(rig.physics.stats().failures == 0);   // 놓기 훅이 다 거름(Box2D 에 넘기지 않음)
    // 다각형이 일직선이면 볼록 껍질이 안 나옴 → 만들기 실패로 셈(놓기는 됨)
    Stage s;
    CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [ { "key": "a", "parts": [ { "type": "PolygonCollider2D", "points": [[0, 0], [5, 0], [10, 0]] } ] } ] })"), rig.reg));
    rig.physics.flush();
    CHECK(rig.physics.stats().failures == 1 && collider<PolygonCollider2D>(s, "a")->handle() == 0);
}

// ---------------------------------------------------------------- 결정성

static uint64_t mix(uint64_t h, uint64_t v) {
    h ^= v;
    return h * 1099511628211ull;
}
static uint64_t bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

static uint64_t runPile() {
    Rig rig;
    String text = R"({ "stage": 1, "nodes": [ { "key": "floor", "parts": [ { "type": "Transform2D", "position": [0, 300] }, { "type": "BoxCollider2D", "size": [600, 20] } ] })";
    for (int i = 0; i < 40; ++i) {
        char node[256];
        std::snprintf(node, sizeof node, R"(, { "key": "b%d", "parts": [ { "type": "Transform2D", "position": [%d, %d], "rotation": %d }, { "type": "RigidBody2D" }, { "type": "%s", "hitEvents": true%s } ] })",
                      i, (i % 8) * 23 - 90, -(i / 8) * 30, i, i % 3 == 0 ? "CircleCollider2D" : i % 3 == 1 ? "BoxCollider2D" : "CapsuleCollider2D",
                      i % 3 == 0 ? R"(, "radius": 9)" : i % 3 == 1 ? R"(, "size": [18, 14])" : R"(, "radius": 5)");
        text += node;
    }
    text += " ] }";
    Stage s;
    CHECK(s.place(parseOk(text.cStr()), rig.reg) && s.failures() == 0);
    uint64_t h = 1469598103934665603ull;
    for (int step = 0; step < 240; ++step) {
        rig.physics.step();
        for (const PhysicsEvent2D& e : rig.physics.stepEvents()) {
            h = mix(h, uint64_t(e.kind));
            h = mix(h, e.shapeA);
            h = mix(h, e.shapeB);
            h = mix(h, bits(e.point.x));
            h = mix(h, bits(e.strength));
        }
    }
    for (int i = 0; i < 40; ++i) {
        char key[8];
        std::snprintf(key, sizeof key, "b%d", i);
        const Transform2D<>* t = t2(s, key);
        h = mix(h, bits(globalPos(t).x));
        h = mix(h, bits(globalPos(t).y));
        h = mix(h, bits(globalAngle(t)));
    }
    return h;
}

static void testDeterminism() {
    const uint64_t a = runPile();
    const uint64_t b = runPile();
    CHECK(a == b);
    std::printf("  pile hash %016llx\n", static_cast<unsigned long long>(a));
}

// ---------------------------------------------------------------- 스텝 작업·tick 누적·편집 표식

static void testUpdator() {
    StageScene2DContext ctx2(nullptr, nullptr);
    PhysicsWorld2D physics;
    StageRegistry reg;
    CHECK(ctx2.registerParts(reg) && physics.registerParts(reg) && physics.running());
    Stage s;
    CHECK(s.place(parseOk(DROP), reg));
    const uint64_t before = physics.stats().steps;
    Updator::update(Duration::ms(100));   // 16,667µs 주기: 100,000µs 안에 다섯 번(여섯째는 100,002µs)
    CHECK(physics.stats().steps - before == 5);
    CHECK(physics.tickEvents().empty());   // tick 끝(PRIORITY_PHYSICS2D_TICK)에서 비움
    CHECK(globalPos(t2(s, "ball")).y > 0.0f);
    physics.setRunning(false);
    Updator::update(Duration::ms(100));
    CHECK(physics.stats().steps - before == 5);
    CHECK(physics.setStepPeriod(Duration::us(10'000)));
    physics.setRunning(true);
    Updator::update(Duration::ms(55));   // 새 주기 10ms: 경계(50ms)를 비켜 다섯 번
    CHECK(physics.stats().steps - before == 10);
    s.unload();

    // 편집 표식이면 스텝 작업을 멈춤
    PhysicsWorld2D tool;
    StageRegistry editReg;
    editReg.setEditing(true);
    CHECK(tool.registerParts(editReg) && !tool.running());
    CHECK(!tool.registerParts(editReg));   // 이름 겹침
}

// ---------------------------------------------------------------- 디버그 그리기

// ---------------------------------------------------------------- 발판(PH3)

static const char* PLATFORM = R"({ "stage": 1, "nodes": [
    { "key": "plat", "parts": [ { "type": "Transform2D", "position": [0, 200] }, { "type": "BoxCollider2D", "size": [100, 8], "oneWay": [0, -1] } ] },
    { "key": "floor", "parts": [ { "type": "Transform2D", "position": [0, 400] }, { "type": "BoxCollider2D", "size": [400, 8] } ] },
    { "key": "ball", "parts": [ { "type": "Transform2D", "position": [0, 100] }, { "type": "RigidBody2D" }, { "type": "CircleCollider2D", "radius": 8 } ] }
] })";

static void testOneWayFromAbove() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(PLATFORM), rig.reg) && s.failures() == 0);
    rig.physics.flush();
    const b2ShapeId plat = shapeIdOf(*collider<BoxCollider2D>(s, "plat"));
    CHECK(b2Shape_ArePreSolveEventsEnabled(plat) && !b2Body_IsContactRecyclingEnabled(b2Shape_GetBody(plat)));   // oneWay 몸만 재활용 끔
    const b2ShapeId floor = shapeIdOf(*collider<BoxCollider2D>(s, "floor"));
    CHECK(!b2Shape_ArePreSolveEventsEnabled(floor) && b2Body_IsContactRecyclingEnabled(b2Shape_GetBody(floor)));
    for (int i = 0; i < 120; ++i) { rig.physics.step(); }
    CHECK(near(globalPos(t2(s, "ball")).y, 188.0f, 0.5f));   // 윗면 196 − 반지름 8
    // 빠른 낙하(약 600 px/s — 한 스텝 10 px, 고정 투기 거리만이면 뚫음)
    b2Body_SetTransform(bodyIdOf(*body(s, "ball")), b2Vec2{ 0, 100 }, b2Rot{ 1, 0 });
    b2Body_SetLinearVelocity(bodyIdOf(*body(s, "ball")), b2Vec2{ 0, 600 });
    for (int i = 0; i < 120; ++i) { rig.physics.step(); }
    CHECK(near(globalPos(t2(s, "ball")).y, 188.0f, 0.5f));
}

static void testOneWayFromBelow() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [
        { "key": "plat", "parts": [ { "type": "Transform2D", "position": [0, 200] }, { "type": "BoxCollider2D", "size": [100, 8], "oneWay": [0, -1] } ] },
        { "key": "ball", "parts": [ { "type": "Transform2D", "position": [0, 300] }, { "type": "RigidBody2D", "linearVelocity": [0, -450] },
                                    { "type": "CircleCollider2D", "radius": 8 } ] },
        { "key": "side", "parts": [ { "type": "Transform2D", "position": [-150, 200] }, { "type": "RigidBody2D", "gravityScale": 0, "linearVelocity": [300, 0] },
                                    { "type": "CircleCollider2D", "radius": 3 } ] }
    ] })"), rig.reg) && s.failures() == 0);
    float minY = 1e9f;
    for (int i = 0; i < 240; ++i) {   // 올라 −23 근처까지 약 1.4 초, 188 로 떨어지기 약 1.2 초
        rig.physics.step();
        minY = std::fmin(minY, globalPos(t2(s, "ball")).y);
    }
    CHECK(minY < 180.0f);                                     // 발판을 뚫고 올라감
    CHECK(near(globalPos(t2(s, "ball")).y, 188.0f, 0.5f));   // 떨어지며 위에 얹힘
    CHECK(globalPos(t2(s, "side")).x > 100.0f);               // 옆에서 오면 지나감(법선이 45° 밖)
}

static void testOneWayRotatedAndMoving() {
    Rig rig;
    Stage s;
    // 돌린 발판(π/2): 법선 (0, −1) → (1, 0). 오른쪽에서 오면 막고 왼쪽에서 오면 지나감
    CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [
        { "key": "wall", "parts": [ { "type": "Transform2D", "position": [0, 0], "rotation": 1.5707964 },
                                    { "type": "BoxCollider2D", "size": [100, 8], "oneWay": [0, -1] } ] },
        { "key": "fromRight", "parts": [ { "type": "Transform2D", "position": [60, -20] }, { "type": "RigidBody2D", "gravityScale": 0, "linearVelocity": [-200, 0] },
                                         { "type": "CircleCollider2D", "radius": 5 } ] },
        { "key": "fromLeft", "parts": [ { "type": "Transform2D", "position": [-60, 20] }, { "type": "RigidBody2D", "gravityScale": 0, "linearVelocity": [200, 0] },
                                        { "type": "CircleCollider2D", "radius": 5 } ] },
        { "key": "lift", "parts": [ { "type": "Transform2D", "position": [300, 200] }, { "type": "RigidBody2D", "kind": "KINEMATIC" },
                                    { "type": "BoxCollider2D", "size": [80, 8], "oneWay": [0, -1] } ] },
        { "key": "rider", "parts": [ { "type": "Transform2D", "position": [300, 188] }, { "type": "RigidBody2D" }, { "type": "BoxCollider2D", "size": [16, 16] } ] }
    ] })"), rig.reg) && s.failures() == 0);
    for (int i = 0; i < 30; ++i) { rig.physics.step(); }   // 얹힘
    Transform2D<>* lt = t2(s, "lift");
    for (int i = 1; i <= 60; ++i) {
        lt->setLocalPosition(vec2(300, 200.0f - float(i) * 2.0f));   // 2 px/스텝 올라감
        rig.physics.step();
        if (i == 30) { CHECK(near(globalPos(t2(s, "rider")).y, 140.0f - 4.0f - 8.0f, 3.0f)); }   // 실려 감(한 스텝 이동 안쪽)
    }
    for (int i = 0; i < 120; ++i) { rig.physics.step(); }   // 발판이 멈추면 올라가던 속도로 떴다가(약 0.8 초) 위에서 다시 얹힘
    CHECK(globalPos(t2(s, "fromRight")).x > 0.0f && globalPos(t2(s, "fromRight")).x < 12.0f);   // 벽 오른면(4) + 반지름 근처에서 멈춤
    CHECK(globalPos(t2(s, "fromLeft")).x > 100.0f);
    CHECK(near(globalPos(t2(s, "rider")).y, 80.0f - 4.0f - 8.0f, 1.0f));   // 발판 80 의 윗면 − 반 크기
    // 체인 oneWay: 조각마다 사전 풀이
    Stage c;
    CHECK(c.place(parseOk(R"({ "stage": 1, "nodes": [
        { "key": "rail", "parts": [ { "type": "ChainCollider2D", "points": [[0, 500], [50, 500], [100, 500]], "oneWay": [0, -1] } ] } ] })"), rig.reg));
    rig.physics.flush();
    b2ShapeId seg[2];
    CHECK(b2Chain_GetSegments(chainIdOf(*collider<ChainCollider2D>(c, "rail")), seg, 2) == 2);
    CHECK(b2Shape_ArePreSolveEventsEnabled(seg[0]) && b2Shape_ArePreSolveEventsEnabled(seg[1]));
}

static void testPassThrough() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(PLATFORM), rig.reg) && s.failures() == 0);
    for (int i = 0; i < 120; ++i) { rig.physics.step(); }
    CHECK(near(globalPos(t2(s, "ball")).y, 188.0f, 0.5f));
    const Entity ball = s.find(StageKey("ball")), plat = s.find(StageKey("plat")), floor = s.find(StageKey("floor"));
    CHECK(!rig.physics.passThrough(ball, floor));   // oneWay 아님
    CHECK(!rig.physics.passThrough(plat, plat));    // 몸 없음
    CHECK(!rig.physics.passThrough(Entity(nullptr), plat));
    CHECK(b2Body_IsAwake(bodyIdOf(*body(s, "ball"))) == false);   // 얹혀 잠듦 — passThrough 가 깨워야 함
    CHECK(rig.physics.passThrough(ball, plat) && rig.physics.passThrough(ball, plat) && rig.physics.stats().passPairs == 1);
    bool released = false;
    for (int i = 0; i < 120; ++i) {
        rig.physics.step();
        if (!released && rig.physics.stats().passPairs == 0) {
            released = true;
            CHECK(globalPos(t2(s, "ball")).y > 204.0f - 1.0f);   // AABB 가 떨어진 뒤에야 풂(아랫면 204 + 반지름 밖)
        }
    }
    CHECK(released);
    CHECK(near(globalPos(t2(s, "ball")).y, 388.0f, 0.5f));   // 아래 바닥(윗면 396)
    // 지울 때 짝이 사라짐
    Stage again;
    CHECK(again.place(parseOk(R"({ "stage": 1, "nodes": [
        { "key": "b2", "parts": [ { "type": "Transform2D", "position": [0, 150] }, { "type": "RigidBody2D" }, { "type": "CircleCollider2D", "radius": 8 } ] } ] })"), rig.reg));
    rig.physics.flush();
    CHECK(rig.physics.passThrough(again.find(StageKey("b2")), plat) && rig.physics.stats().passPairs == 1);
    again.unload();
    reap();
    CHECK(rig.physics.stats().passPairs == 0);
}

static void testConveyor() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [
        { "key": "beltR", "parts": [ { "type": "Transform2D", "position": [0, 200] }, { "type": "BoxCollider2D", "size": [400, 8], "tangentSpeed": 60 } ] },
        { "key": "beltL", "parts": [ { "type": "Transform2D", "position": [0, 400] }, { "type": "BoxCollider2D", "size": [400, 8], "tangentSpeed": -60 } ] },
        { "key": "a", "parts": [ { "type": "Transform2D", "position": [0, 186] }, { "type": "RigidBody2D" }, { "type": "BoxCollider2D", "size": [16, 16] } ] },
        { "key": "b", "parts": [ { "type": "Transform2D", "position": [0, 386] }, { "type": "RigidBody2D" }, { "type": "BoxCollider2D", "size": [16, 16] } ] }
    ] })"), rig.reg) && s.failures() == 0);
    for (int i = 0; i < 120; ++i) { rig.physics.step(); }
    const float va = b2Body_GetLinearVelocity(bodyIdOf(*body(s, "a"))).x, vb = b2Body_GetLinearVelocity(bodyIdOf(*body(s, "b"))).x;
    CHECK(near(va, -60.0f, 3.0f) && near(vb, -va, 1e-3f));   // 표면 속도로 실려 감(Box2D 부호 그대로 — 위에 얹힌 몸은 + 면 −x), 반대 부호면 반대로
}

static void testDebugDraw() {
    Rig rig;
    Stage s;
    CHECK(s.place(parseOk(DROP), rig.reg));
    Scene2D<> scene;
    SpritePipeline pipe;   // 가짜 머티리얼은 파이프라인을 읽지 않음
    const int created = g_fake2dCreated;
    CHECK(rig.physics.setDebugDraw(&scene, &pipe, PhysicsWorld2D::DRAW_SHAPES | PhysicsWorld2D::DRAW_CONTACTS));
    CHECK(g_fake2dCreated == created + 3 && rig.physics.debugDrawFlags() != 0);
    for (int i = 0; i < 80; ++i) { rig.physics.step(); }
    CHECK(rig.physics.setDebugDraw(&scene, &pipe, PhysicsWorld2D::DRAW_BOUNDS));
    CHECK(g_fake2dCreated == created + 3);   // 머티리얼은 한 번
    CHECK(rig.physics.setDebugDraw(nullptr, nullptr, 0) && rig.physics.debugDrawFlags() == 0);
    rig.physics.debugDrawNow();   // 꺼져 있으면 아무것도 안 함
}

int main() {
    testUnits();
    testDrop();
    testSync();
    testShapes();
    testChainOneSided();
    testSensor();
    testInvalidate();
    testQueries();
    testErrors();
    testDeterminism();
    testUpdator();
    testDebugDraw();
    testOneWayFromAbove();
    testOneWayFromBelow();
    testOneWayRotatedAndMoving();
    testPassThrough();
    testConveyor();
    reap();
    std::printf("physics2d: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
