// 2D 물리 맥락(spec-52 PH2) CPU 단위 시험. tests/unit/physics2d/build.bat 이 Box2D 소스와 함께 짓습니다.
//   단위(길이 단위 잠금·중력 기본), 놓기·떨어져 내려앉기, 동기화 셋(동적 물리 → Transform2D·부모 밑 동적, 키네마틱 Transform2D → 목표,
//   정적 옮김), 조상 몸 찾기(Transform2D 사슬)·조상 없는 모양의 정적 몸, 스케일 바뀜 다시 만들기, 모양 다섯(체인 한 면 포함),
//   이벤트(접촉 시작·hit·센서 들어옴/나감, 두 보기, 지운 모양 무효), 질의(레이·모든 레이·겹침·경계·모양 던지기·걸러내기),
//   칸 오류, 같은 입력 두 번 자세·이벤트 해시, 스텝 작업(Updator)·tick 누적 비움·편집 표식, 디버그 그리기 켜고 끄기.
//   PH3 발판: oneWay(위에서 내려앉음·빠른 낙하·아래서 뚫고 올라와 얹힘·옆 통과·돌린 발판·키네마틱 발판에 실려 감·체인 조각 사전 풀이),
//   재활용 끔 표시, passThrough(내려 떨어져 아래 바닥에 닿음·짝 풀림·거절·지울 때 짝 사라짐), tangentSpeed(컨베이어 양방향).
//   PH4 타일맵 충돌: 표 없음(종류 1 이상 SOLID — 덩어리마다 윤곽 고리 하나, 구멍은 안쪽 고리), 종류 표(SOLID 두 종류 한 고리·조각 재질,
//   이음새 없이 미끄러짐, ONE_WAY 선분·아래서 뚫고 얹힘·passThrough, POLYGON 경사·가로 뒤집기, sensor SOLID 칸 상자·센서 이벤트),
//   다시 짓기(setTile 뒤 다음 스텝 한 번, 안 고치면 그대로), 거울·배율 변환, 칸 오류, 256² 짓기 측정(수치만).
//   PH5 측정: 상자 피라미드 1000·5000 몸의 스텝 시간(동기화 포함, 수치만).
// GPU 가 없으므로 그래픽스 앞면은 tests/unit/stage 의 가짜(fake_gfx·fake_sprite·fake_draw2d)를 씁니다.

#include "../../../src/physics/yr_physics_world2d_box2d.h"
#include "../../../src/scene/yr_stage_scene2d.h"
#include "../../../src/core/yr_update.h"
#include "../../../src/core/yr_pack_format.h"
#include "../../../src/core/yr_texture_asset.h"
#include "../../../src/platform/yr_file.h"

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

// ---------------------------------------------------------------- 월드 한도(B2_MAX_WORLDS 16, spec-61)

static void testWorldLimit() {
    {
        PhysicsWorld2D worlds[B2_MAX_WORLDS];
        for (const PhysicsWorld2D& w : worlds) { CHECK(w.handle() != 0); }
        // 한도를 넘긴 맥락은 비어 있음: 부품은 받되 몸을 만들지 않고, 스텝·질의·값 정하기는 아무것도 하지 않음
        Rig over;
        CHECK(over.physics.handle() == 0);
        Stage s;
        CHECK(s.place(parseOk(R"({ "stage": 1, "nodes": [
            { "key": "ball", "parts": [ { "type": "Transform2D", "position": [3, 4] }, { "type": "RigidBody2D" }, { "type": "CircleCollider2D", "radius": 10 } ] }
        ] })"), over.reg));
        over.physics.setGravity(vec2(0, 100));
        CHECK(over.physics.setHitEventThreshold(1.0f));
        for (int i = 0; i < 10; ++i) { over.physics.step(); }
        over.physics.flush();
        CHECK(body(s, "ball")->handle() == 0 && over.physics.stats().steps == 0);
        CHECK(near(globalPos(t2(s, "ball")).y, 4.0f, 0.0f));
        PhysicsHit2D hit;
        Array<PhysicsHit2D> hits;
        CHECK(!over.physics.rayCast(vec2(-50, 4), vec2(50, 4), &hit) && over.physics.overlapCircle(vec2(3, 4), 5.0f, &hits) == 0);
    }
    reap();
    PhysicsWorld2D again;   // 자리가 돌아옴
    CHECK(again.handle() != 0);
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

// ---------------------------------------------------------------- 타일맵 충돌(PH4)

/// 메모리 팩(tests/unit/stage/test_stage_scene2d.cpp 와 같은 꼴).
class MemoryPack {
public:
    void add(AssetType type, const char* path, String content) { files.pushBack({ type, path, std::move(content) }); }
    bool attach() {
        Array<size_t> order(files.size());
        for (size_t i = 0; i < order.size(); ++i) { order[i] = i; }
        auto less = [&](size_t a, size_t b) {
            return files[a].type != files[b].type ? uint32_t(files[a].type) < uint32_t(files[b].type) : files[a].path < files[b].path;
        };
        for (size_t i = 0; i < order.size(); ++i) {
            for (size_t j = i + 1; j < order.size(); ++j) {
                if (less(order[j], order[i])) { const size_t t = order[i]; order[i] = order[j]; order[j] = t; }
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
        const size_t tableEnd = sizeof(h) + sizeof(PackBundle) + sizeof(PackRegion) + entries.size() * sizeof(PackEntry) + paths.size();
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
        uint8_t* q = bytes.data();
        std::memcpy(q, &h, sizeof(h)); q += sizeof(h);
        std::memcpy(q, &b, sizeof(b)); q += sizeof(b);
        std::memcpy(q, &g, sizeof(g)); q += sizeof(g);
        if (!entries.empty()) { std::memcpy(q, entries.data(), entries.size() * sizeof(PackEntry)); }
        q += entries.size() * sizeof(PackEntry);
        std::memcpy(q, paths.data(), paths.size());
        std::memcpy(bytes.data() + regionOffset, region.data(), region.size());
        return attachAssetPack(bytes.data(), bytes.size());
    }
private:
    struct File { AssetType type; String path; String bytes; };
    Array<File> files;
    Array<uint8_t> bytes;
};

/// 칸 글('.' 빈 칸, '1'~'4' 그 번호, '5' 4 번 가로 뒤집기, '6' 5 번) → TileCell 바이트의 base64.
static String tileCells(const char* const* rows, uint32_t w, uint32_t h) {
    Array<uint8_t> raw;
    for (uint32_t y = 0; y < h; ++y) {
        for (const char* c = rows[y]; c < rows[y] + w; ++c) {
            uint16_t tile = 0;
            uint8_t flags = 0;
            if (*c >= '1' && *c <= '4') { tile = uint16_t(*c - '0'); }
            else if (*c == '5') { tile = 4; flags = TILE_FLIP_X; }
            else if (*c == '6') { tile = 5; }
            raw.pushBack(uint8_t(tile & 0xFF));
            raw.pushBack(uint8_t(tile >> 8));
            raw.pushBack(flags);
            raw.pushBack(0);
        }
    }
    static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    String out;
    for (size_t i = 0; i < raw.size(); i += 3) {
        const uint32_t n = (uint32_t(raw[i]) << 16) | (i + 1 < raw.size() ? uint32_t(raw[i + 1]) << 8 : 0u) | (i + 2 < raw.size() ? uint32_t(raw[i + 2]) : 0u);
        out.pushBack(A[(n >> 18) & 63]);
        out.pushBack(A[(n >> 12) & 63]);
        out.pushBack(i + 1 < raw.size() ? A[(n >> 6) & 63] : '=');
        out.pushBack(i + 2 < raw.size() ? A[n & 63] : '=');
    }
    return out;
}

static String tileMapJson(const char* const* rows, uint32_t w, uint32_t h) {
    char head[160];
    std::snprintf(head, sizeof(head), R"({ "cell": [16, 16], "layers": [ { "name": "ground", "tileset": "m/t.tileset", "size": [%u, %u], "cells": ")", w, h);
    String out = head;
    out += tileCells(rows, w, h);
    out += "\" } ] }";
    return out;
}

//   x: 0   1   2   3   4   5   6   7   8   9  10  11       (칸 16px, 바닥 윗변 y 80)
static const char* const LEVEL_ROWS[6] = {
    "............",
    "............",
    "......2222..",   // 한 방향(종류 2) 윗변 y 32, x 96~160
    "............",
    ".4.5.......6",   // 경사(4)·뒤집은 경사(5)·센서(종류 5) — 표가 없으면 모두 바닥에 붙은 SOLID
    "111133111111",   // 바닥: 종류 1·3
};
static const char* const HOLE_ROWS[4] = {
    "11111.",
    "1...1.",
    "11111.",
    ".....1",         // 꼭짓점 하나로만 닿은 칸은 따로 고리
};

static AssetManager* g_assets = nullptr;

/// 타일 시험의 묶음: 2D 맥락에 가짜 파이프라인을 주어 TileMap 렌더러가 편집용 칸을 들게 함(씬 없음).
struct TileRig {
    SpritePipeline pipe;   // 가짜 머티리얼은 파이프라인을 읽지 않음
    StageScene2DContext ctx2{ nullptr, &pipe };
    PhysicsWorld2D physics;
    StageRegistry reg;
    TileRig() {
        CHECK(ctx2.registerParts(reg));
        CHECK(physics.registerParts(reg));
        physics.setRunning(false);
    }
};

static TileMap* liveMap(const Stage& s, const char* key) {
    const auto t = s.find(StageKey(key)).getComponent<StageTileMap2D>();
    return t && t->live ? &t->renderer->map : nullptr;
}

static void testTileSolid() {
    TileRig rig;
    Stage s;
    CHECK(s.loadSync(*g_assets, "tsolid.yrstage", rig.reg) && s.failures() == 0);
    rig.physics.flush();
    const TileMapCollider2D* tc = collider<TileMapCollider2D>(s, "level");
    CHECK(tc && tc->handle() == 0 && tc->rec->id == 1);
    CHECK(tc && tc->shapeCount() == 2);   // 표 없음: 모두 SOLID — 바닥(경사·센서 칸이 붙음) 고리 하나, 한 방향 줄 고리 하나
    for (int i = 0; i < 90; ++i) { rig.physics.step(); }
    CHECK(near(globalPos(t2(s, "ball")).y, 72.0f, 0.5f));   // 바닥 윗변 80 − 반지름 8
    // 구멍 난 덩어리: 바깥 고리 + 안쪽 고리, 대각으로 닿지 않은 칸은 따로
    Stage h;
    CHECK(h.loadSync(*g_assets, "thole.yrstage", rig.reg) && h.failures() == 0);
    rig.physics.flush();
    const TileMapCollider2D* hc = collider<TileMapCollider2D>(h, "level");
    CHECK(hc && hc->shapeCount() == 3);
    Array<b2ShapeId> segs;
    uint32_t segments = 0;
    for (const UniquePtr<detail::PhysicsShape2DRec>& piece : hc->rec->pieces) {
        for (const uint64_t c : piece->chains) { segments += uint32_t(b2Chain_GetSegmentCount(chainIdOf(c))); }
    }
    CHECK(segments == 4 + 4 + 4);   // 곧은 변은 합침: 바깥 사각 4, 구멍 4, 따로 칸 4
    // 구멍 안의 공은 구멍 바닥(안쪽 고리의 윗면 = 칸 2 행 윗변 y 32 + 원점 (300, 0))에 얹힘
    for (int i = 0; i < 90; ++i) { rig.physics.step(); }
    CHECK(near(globalPos(t2(h, "inside")).y, 32.0f - 4.0f, 0.5f));
}

static void testTileKinds() {
    TileRig rig;
    Stage s;
    CHECK(s.loadSync(*g_assets, "tkinds.yrstage", rig.reg) && s.failures() == 0);
    rig.physics.flush();
    const TileMapCollider2D* tc = collider<TileMapCollider2D>(s, "level");
    CHECK(tc && tc->rec->pieces.size() == 4);   // SOLID 무리(1·3), 한 방향(2), 경사(4), 센서(5)
    CHECK(tc && tc->shapeCount() == 1 + 1 + 2 + 1);
    // SOLID 두 종류가 한 고리: 윗면은 종류가 바뀌는 곳에서만 조각이 나뉨, 조각 재질은 그 칸 종류
    const detail::PhysicsShape2DRec* solid = nullptr;
    for (const UniquePtr<detail::PhysicsShape2DRec>& piece : tc->rec->pieces) {
        if (!piece->chains.empty()) { solid = piece.get(); }
    }
    CHECK(solid && solid->chains.size() == 1);
    if (solid) {
        b2ShapeId seg[32];
        const int n = b2Chain_GetSegments(chainIdOf(solid->chains[0]), seg, 32);
        bool sawLow = false;
        for (int i = 0; i < n; ++i) { sawLow = sawLow || near(b2Shape_GetFriction(seg[i]), 0.1f, 1e-6f); }
        CHECK(n > 4 && sawLow);
    }
    b2ShapeId oneWayShape = b2_nullShapeId;
    for (const UniquePtr<detail::PhysicsShape2DRec>& piece : tc->rec->pieces) {
        if (piece->material.oneWay.y == -1.0f) { oneWayShape = shapeIdOf(piece->parts[0]); }   // ONE_WAY 기본 법선 (0, −1)
    }
    CHECK(b2Shape_IsValid(oneWayShape) && b2Shape_ArePreSolveEventsEnabled(oneWayShape) && b2Shape_GetType(oneWayShape) == b2_segmentShape);
    // 한 방향: 위에서 얹힘(윗변 32 − 반지름 8), 아래서 올라온 공은 뚫고 올라가 얹힘
    float minY = 1e9f;
    for (int i = 0; i < 200; ++i) {   // 올라 −220 근처까지 1.3 초, 떨어져 얹히기 1.3 초
        rig.physics.step();
        minY = std::fmin(minY, globalPos(t2(s, "up")).y);
    }
    CHECK(near(globalPos(t2(s, "drop")).y, 24.0f, 0.5f));
    CHECK(minY < 20.0f && near(globalPos(t2(s, "up")).y, 24.0f, 0.5f));
    // 이음새 없이 미끄러짐: 종류 1 → 3 → 1 바닥 위 상자의 y 가 흔들리지 않음
    float maxDev = 0.0f;
    b2Body_SetLinearVelocity(bodyIdOf(*body(s, "slider")), b2Vec2{ 150, 0 });   // 종류 3(64~96) 위에서 종류 1 로 넘어감
    for (int i = 0; i < 60; ++i) {
        rig.physics.step();
        maxDev = std::fmax(maxDev, std::fabs(globalPos(t2(s, "slider")).y - 72.0f));
    }
    CHECK(globalPos(t2(s, "slider")).x > 100.0f && maxDev < 0.3f);
    // 경사·뒤집은 경사: 아래로 쏜 레이가 빗변에 맞음
    PhysicsHit2D hit;
    CHECK(rig.physics.rayCast(vec2(28, 0), vec2(28, 200), &hit) && near(hit.point.y, 68.0f, 0.05f) && hit.node == s.find(StageKey("level")));
    CHECK(rig.physics.rayCast(vec2(52, 0), vec2(52, 200), &hit) && near(hit.point.y, 68.0f, 0.05f));
    // 센서 칸: 지나간 공이 센서 이벤트를 남기고 바닥에 얹힘
    bool sensed = false;
    for (const PhysicsEvent2D& e : rig.physics.tickEvents()) {
        sensed = sensed || (e.kind == PhysicsEvent2DKind::SENSOR_BEGIN && e.nodeA == s.find(StageKey("level")) && e.nodeB == s.find(StageKey("probe")));
    }
    CHECK(sensed && near(globalPos(t2(s, "probe")).y, 74.0f, 0.5f));   // 바닥 윗변 80 − 반지름 6
    // passThrough(몸, 타일 노드): 한 방향 조각과의 짝, 바닥까지 떨어짐
    CHECK(rig.physics.passThrough(s.find(StageKey("drop")), s.find(StageKey("level"))) && rig.physics.stats().passPairs == 1);
    for (int i = 0; i < 90; ++i) { rig.physics.step(); }
    CHECK(near(globalPos(t2(s, "drop")).y, 72.0f, 0.5f) && rig.physics.stats().passPairs == 0);
}

static void testTileRebuild() {
    TileRig rig;
    Stage s;
    CHECK(s.loadSync(*g_assets, "tsolid.yrstage", rig.reg) && s.failures() == 0);
    for (int i = 0; i < 60; ++i) { rig.physics.step(); }
    TileMap* map = liveMap(s, "level");
    const TileMapCollider2D* tc = collider<TileMapCollider2D>(s, "level");
    CHECK(map && tc && tc->rec->builtMap == map);   // 렌더러가 살아 있으면 그 편집용 칸을 읽음
    if (!map || !tc) { return; }
    const uint64_t chain0 = tc->rec->pieces[0]->chains[0];
    rig.physics.step();
    CHECK(tc->rec->pieces[0]->chains[0] == chain0);   // 안 고치면 다시 짓지 않음
    // 공 밑 바닥 세 칸을 비움(틈 112~160): 고친 것은 모아 다음 스텝 앞에서 한 번
    const uint64_t e0 = map->layer(0).editCount();
    CHECK(map->layer(0).setTile(7, 5, TileCell{}) && map->layer(0).setTile(8, 5, TileCell{}) && map->layer(0).setTile(9, 5, TileCell{}));
    const uint64_t e1 = map->layer(0).editCount();
    CHECK(e1 > e0);
    CHECK(map->layer(0).setTile(3, 5, map->layer(0).getTile(3, 5)) && map->layer(0).editCount() == e1);   // 같은 값은 고침이 아님
    for (int i = 0; i < 60; ++i) { rig.physics.step(); }
    CHECK(tc->rec->builtEdits == map->layer(0).editCount());
    CHECK(globalPos(t2(s, "ball")).y > 120.0f);   // 구멍으로 떨어짐
    CHECK(rig.physics.stats().failures == 0);
}

static void testTileTransform() {
    TileRig rig;
    Stage s;
    CHECK(s.loadSync(*g_assets, "txform.yrstage", rig.reg) && s.failures() == 0);
    for (int i = 0; i < 120; ++i) { rig.physics.step(); }
    CHECK(near(globalPos(t2(s, "mball")).y, 72.0f, 0.5f));    // 거울(x −1): 막는 쪽을 지킴
    CHECK(near(globalPos(t2(s, "sball")).y, 152.0f, 0.5f));   // 배율 2: 바닥 윗변 160
}

static void testTileErrors() {
    TileRig rig;
    Stage s;
    CHECK(s.loadSync(*g_assets, "tbad.yrstage", rig.reg));
    CHECK(s.failures() == 6);
    // 층 이름이 없는 것은 놓기는 되고 지을 때 실패(알림 + failures)
    Stage n;
    CHECK(n.loadSync(*g_assets, "tnolayer.yrstage", rig.reg) && n.failures() == 0);
    rig.physics.flush();
    CHECK(rig.physics.stats().failures == 1 && collider<TileMapCollider2D>(n, "level")->shapeCount() == 0);
    rig.physics.step();
    CHECK(rig.physics.stats().failures == 1);   // 같은 출처면 되풀이하지 않음
}

static void testTileMeasure() {
    for (int pattern = 0; pattern < 2; ++pattern) {
        TileRig rig;
        Stage s;
        CHECK(s.loadSync(*g_assets, pattern ? "tbig_level.yrstage" : "tbig_noise.yrstage", rig.reg) && s.failures() == 0);
        const TimePoint t0 = TimePoint::now();
        rig.physics.flush();
        const double first = (TimePoint::now() - t0).seconds() * 1e3;
        TileMap* map = liveMap(s, "level");
        CHECK(map != nullptr);
        if (!map) { continue; }
        map->layer(0).setTile(128, 128, TileCell{ uint16_t(map->layer(0).getTile(128, 128).tile ? 0 : 1) });
        const TimePoint t1 = TimePoint::now();
        rig.physics.step();
        const double again = (TimePoint::now() - t1).seconds() * 1e3;
        const TileMapCollider2D* tc = collider<TileMapCollider2D>(s, "level");
        uint32_t segments = 0;
        for (const UniquePtr<detail::PhysicsShape2DRec>& piece : tc->rec->pieces) {
            for (const uint64_t c : piece->chains) { segments += uint32_t(b2Chain_GetSegmentCount(chainIdOf(c))); }
        }
        std::printf("  tile 256x256 %s: build %.2f ms, edit+step %.2f ms, chains %u, segments %u\n", pattern ? "level" : "noise", first, again,
                    tc->shapeCount(), segments);
    }
}

// ---------------------------------------------------------------- 몸 1000·5000 쌓기 측정(PH5, 수치만)

/// 상자(16px) 피라미드 N 개를 장 파일 부품으로 놓고 300 스텝(5 초) 동안 스텝 시간을 잽니다(동기화 포함, 단일 스레드).
static void testBodyMeasure() {
    for (const uint32_t n : { 1000u, 5000u }) {
        String text = R"({ "stage": 1, "nodes": [
  { "key": "ground", "parts": [ { "type": "Transform2D", "position": [0, 8] }, { "type": "BoxCollider2D", "size": [4000, 16] } ] })";
        uint32_t base = 1;
        while (base * (base + 1) / 2 < n) { ++base; }
        uint32_t placed = 0;
        for (uint32_t row = 0; row < base && placed < n; ++row) {
            const uint32_t count = base - row;
            for (uint32_t i = 0; i < count && placed < n; ++i, ++placed) {
                char node[200];
                std::snprintf(node, sizeof node, R"(,
  { "key": "b%u", "parts": [ { "type": "Transform2D", "position": [%.1f, %.1f] }, { "type": "RigidBody2D" }, { "type": "BoxCollider2D", "size": [16, 16] } ] })",
                              placed, (float(i) - float(count - 1) * 0.5f) * 17.0f, -8.0f - float(row) * 16.5f);
                text += node;
            }
        }
        text += "\n] }";
        Rig rig;
        rig.physics.setGravity(vec2(0.0f, 320.0f));
        Stage s;
        const TimePoint t0 = TimePoint::now();
        CHECK(s.place(parseOk(text.cStr()), rig.reg) && s.failures() == 0);
        rig.physics.flush();
        const double placeMs = (TimePoint::now() - t0).seconds() * 1e3;
        CHECK(rig.physics.stats().bodies == n && rig.physics.stats().failures == 0);
        double total = 0.0, worst = 0.0, last = 0.0;
        constexpr int STEPS = 300;
        for (int i = 0; i < STEPS; ++i) {
            const TimePoint a = TimePoint::now();
            rig.physics.step();
            const double ms = (TimePoint::now() - a).seconds() * 1e3;
            total += ms;
            worst = ms > worst ? ms : worst;
            if (i >= STEPS - 60) { last += ms; }
        }
        const int awake = b2World_GetAwakeBodyCount(worldIdOf(rig.physics));
        std::printf("  bodies %u (pyramid base %u): place %.1f ms, step mean %.3f ms max %.3f ms last-60 mean %.3f ms, awake after 5 s %d\n", n, base,
                    placeMs, total / STEPS, worst, last / 60.0, awake);
        s.unload();
    }
}

static void addTileAssets(MemoryPack& pack) {
    pack.add(AssetType::TEXTURE, "t/a.tex", "32 16");
    pack.add(AssetType::TILE_SET, "m/t.tileset", R"({ "texture": "t/a.tex", "tile": [8, 8], "collision": { "1": 1, "2": 2, "3": 3, "4": 4, "5": 5 } })");
    pack.add(AssetType::TILE_MAP, "m/level.tilemap", tileMapJson(LEVEL_ROWS, 12, 6));
    pack.add(AssetType::TILE_MAP, "m/hole.tilemap", tileMapJson(HOLE_ROWS, 6, 4));
    // 256² 두 꼴: 반반 잡음(최악 — 작은 덩어리가 많음), 땅 + 발판(보통 판)
    Array<String> noise, level;
    uint32_t seed = 12345;
    for (uint32_t y = 0; y < 256; ++y) {
        String a, b;
        for (uint32_t x = 0; x < 256; ++x) {
            seed = seed * 1664525u + 1013904223u;
            a.pushBack((seed >> 16) & 1 ? '1' : '.');
            const bool ground = y >= 224 || (y % 16 == 8 && ((x / 8 + y / 16) % 3) == 0);
            b.pushBack(ground ? '1' : '.');
        }
        noise.pushBack(std::move(a));
        level.pushBack(std::move(b));
    }
    Array<const char*> nrows, lrows;
    for (uint32_t y = 0; y < 256; ++y) { nrows.pushBack(noise[y].data()); lrows.pushBack(level[y].data()); }
    pack.add(AssetType::TILE_MAP, "m/noise.tilemap", tileMapJson(nrows.data(), 256, 256));
    pack.add(AssetType::TILE_MAP, "m/biglevel.tilemap", tileMapJson(lrows.data(), 256, 256));

    pack.add(AssetType::STAGE, "tsolid.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "level", "parts": [ { "type": "Transform2D" }, { "type": "TileMap", "map": "m/level.tilemap" }, { "type": "TileMapCollider2D", "layer": "ground" } ] },
        { "key": "ball", "parts": [ { "type": "Transform2D", "position": [136, 60] }, { "type": "RigidBody2D" }, { "type": "CircleCollider2D", "radius": 8 } ] }
    ] })");
    pack.add(AssetType::STAGE, "thole.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "level", "parts": [ { "type": "Transform2D", "position": [300, 0] }, { "type": "TileMap", "map": "m/hole.tilemap" }, { "type": "TileMapCollider2D" } ] },
        { "key": "inside", "parts": [ { "type": "Transform2D", "position": [340, 20] }, { "type": "RigidBody2D" }, { "type": "CircleCollider2D", "radius": 4 } ] }
    ] })");
    pack.add(AssetType::STAGE, "tkinds.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "level", "parts": [ { "type": "Transform2D" }, { "type": "TileMap", "map": "m/level.tilemap" }, { "type": "TileMapCollider2D", "layer": "ground" } ] },
        { "key": "k1", "parts": [ { "type": "TileCollisionKind2D", "collider": "@level", "kind": 1 } ] },
        { "key": "k3", "parts": [ { "type": "TileCollisionKind2D", "collider": "@level", "kind": 3, "friction": 0.1 } ] },
        { "key": "k2", "parts": [ { "type": "TileCollisionKind2D", "collider": "@level", "kind": 2, "shape": "ONE_WAY" } ] },
        { "key": "k4", "parts": [ { "type": "TileCollisionKind2D", "collider": "@level", "kind": 4, "shape": "POLYGON", "points": [[0, 1], [1, 1], [1, 0]] } ] },
        { "key": "k5", "parts": [ { "type": "TileCollisionKind2D", "collider": "@level", "kind": 5, "sensor": true } ] },
        { "key": "drop", "parts": [ { "type": "Transform2D", "position": [120, 0] }, { "type": "RigidBody2D" }, { "type": "CircleCollider2D", "radius": 8 } ] },
        { "key": "up", "parts": [ { "type": "Transform2D", "position": [140, 60] }, { "type": "RigidBody2D", "linearVelocity": [0, -420] }, { "type": "CircleCollider2D", "radius": 8 } ] },
        { "key": "slider", "parts": [ { "type": "Transform2D", "position": [72, 72] }, { "type": "RigidBody2D", "fixedRotation": true }, { "type": "BoxCollider2D", "size": [16, 16] } ] },
        { "key": "probe", "parts": [ { "type": "Transform2D", "position": [184, 20] }, { "type": "RigidBody2D" }, { "type": "CircleCollider2D", "radius": 6 } ] }
    ] })");
    pack.add(AssetType::STAGE, "txform.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "mirror", "parts": [ { "type": "Transform2D", "scale": [-1, 1] }, { "type": "TileMap", "map": "m/level.tilemap" }, { "type": "TileMapCollider2D" } ] },
        { "key": "mball", "parts": [ { "type": "Transform2D", "position": [-136, 60] }, { "type": "RigidBody2D" }, { "type": "CircleCollider2D", "radius": 8 } ] },
        { "key": "scaled", "parts": [ { "type": "Transform2D", "position": [1000, 0], "scale": [2, 2] }, { "type": "TileMap", "map": "m/level.tilemap" }, { "type": "TileMapCollider2D" } ] },
        { "key": "sball", "parts": [ { "type": "Transform2D", "position": [1272, 110] }, { "type": "RigidBody2D" }, { "type": "CircleCollider2D", "radius": 8 } ] }
    ] })");
    pack.add(AssetType::STAGE, "tbad.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "level", "parts": [ { "type": "TileMap", "map": "m/level.tilemap" }, { "type": "TileMapCollider2D", "oneWay": [0, -1] } ] },
        { "key": "b0", "parts": [ { "type": "TileCollisionKind2D", "collider": "@level", "kind": 0 } ] },
        { "key": "b1", "parts": [ { "type": "TileCollisionKind2D", "collider": "@level", "kind": 256 } ] },
        { "key": "b2", "parts": [ { "type": "TileCollisionKind2D", "collider": "@level", "kind": 4, "shape": "POLYGON", "points": [[0, 0], [1, 1]] } ] },
        { "key": "b3", "parts": [ { "type": "TileCollisionKind2D", "collider": "@level", "kind": 4, "shape": "POLYGON", "points": [[0, 0], [2, 0], [0, 1]] } ] },
        { "key": "b4", "parts": [ { "type": "TileCollisionKind2D", "collider": "@level", "kind": 1, "oneWay": [0, -1] } ] },
        { "key": "ok", "parts": [ { "type": "TileCollisionKind2D", "collider": "@level", "kind": 2, "shape": "ONE_WAY", "oneWay": [0, -1] } ] }
    ] })");
    pack.add(AssetType::STAGE, "tnolayer.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "level", "parts": [ { "type": "TileMap", "map": "m/level.tilemap" }, { "type": "TileMapCollider2D", "layer": "nope" } ] }
    ] })");
    pack.add(AssetType::STAGE, "tbig_noise.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "level", "parts": [ { "type": "TileMap", "map": "m/noise.tilemap" }, { "type": "TileMapCollider2D" } ] } ] })");
    pack.add(AssetType::STAGE, "tbig_level.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "level", "parts": [ { "type": "TileMap", "map": "m/biglevel.tilemap" }, { "type": "TileMapCollider2D" } ] } ] })");
}

int main() {
    testUnits();
    testWorldLimit();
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
    testBodyMeasure();
    {
        MemoryPack pack;
        addTileAssets(pack);
        CHECK(pack.attach());
        AssetManager assets(2);
        assets.addLoader<StageRecord>();
        assets.addLoader<Material2DAsset>();
        assets.addLoader<Texture>();
        assets.addLoader<TileSet>();
        assets.addLoader<TileMap>();
        g_assets = &assets;
        testTileSolid();
        testTileKinds();
        testTileRebuild();
        testTileTransform();
        testTileErrors();
        testTileMeasure();
        g_assets = nullptr;
        reap();
    }
    reap();
    std::printf("physics2d: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
