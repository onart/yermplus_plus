// 3D 물리 들이기(spec-59 PJ1) CPU 단위 시험. tests/unit/physics3d/build.bat 이 Jolt 소스(externals/jolt)와 함께 짓습니다.
//   좌표 부호: 엔진 규약(왼손, Y-up, 앞면 시계)을 바꾸지 않고 넘길 때 각속도 적분이 엔진 사원수 회전과 같은 쪽,
//   힘점의 토크가 엔진 외적과 같은 부호, 엔진 앞면(시계) 삼각형의 Jolt 법선이 바깥, 볼록 껍질 면 법선이 바깥,
//   CharacterVirtual(위 +Y)이 바닥에 서고 땅 법선이 +Y.
//   걸러내기: ObjectLayerPairFilterMask 의 category·mask 비트 수(JPH_OBJECT_LAYER_BITS / 2).
//   결정성: 같은 쌓기 장면 두 번 자세 해시 같음(해시를 찍어 플랫폼 사이 비교에 씀).
//   측정(수치만): 상자 기둥 격자 1000·5000(잠들기 끔)의 스텝 시간 — build.bat 의 release(결정성 켬)·nodet(끔) 두 판을 견줌.
//   그 뒤 엔진 층(PhysicsWorld3D·부품) 시험은 test_physics3d_world.cpp(spec-59 PJ2) — Jolt 타입을 내린 다음 맥락이 다시 등록함.
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterMask.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceMask.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterMask.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>

#include "../../../src/math/yr_math.h"
#include "../../../src/core/yr_time.h"

#include <cstdio>
#include <cstdint>

using namespace JPH;

static int g_checks = 0, g_failed = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failed; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

#ifdef JPH_CROSS_PLATFORM_DETERMINISTIC
static const char* const VARIANT = "deterministic";
#else
static const char* const VARIANT = "non-deterministic";
#endif

static bool near(float a, float b, float eps) { return a - b <= eps && b - a <= eps; }

// ---------------------------------------------------------------- 월드 틀(층 둘: 움직임·정지, 마스크 걸러내기)

namespace {
    const BroadPhaseLayer BP_MOVING(0), BP_STATIC(1);
    constexpr uint32_t GROUP_STATIC = 1u << 0, GROUP_MOVING = 1u << 1;

    struct World {
        BroadPhaseLayerInterfaceMask bp{ 2 };
        ObjectVsBroadPhaseLayerFilterMask objVsBp{ bp };
        ObjectLayerPairFilterMask pair;
        TempAllocatorImpl temp{ 64u * 1024u * 1024u };
        JobSystemSingleThreaded jobs{ cMaxPhysicsJobs };
        PhysicsSystem system;
        explicit World(uint maxBodies) {
            bp.ConfigureLayer(BP_STATIC, GROUP_STATIC, 0);
            bp.ConfigureLayer(BP_MOVING, GROUP_MOVING, 0);
            system.Init(maxBodies, 0, maxBodies * 4, maxBodies * 4, bp, objVsBp, pair);
            system.SetGravity(Vec3(0.0f, -9.81f, 0.0f));
        }
        BodyInterface& bodies() { return system.GetBodyInterface(); }
        BodyID add(const Shape* shape, RVec3 pos, EMotionType motion, Quat rot = Quat::sIdentity(), bool allowSleep = true) {
            const bool moving = motion != EMotionType::Static;
            const ObjectLayer layer = ObjectLayerPairFilterMask::sGetObjectLayer(moving ? GROUP_MOVING : GROUP_STATIC,
                                                                                 moving ? (GROUP_MOVING | GROUP_STATIC) : GROUP_MOVING);
            BodyCreationSettings s(shape, pos, rot, motion, layer);
            s.mAllowSleeping = allowSleep;
            return bodies().CreateAndAddBody(s, moving ? EActivation::Activate : EActivation::DontActivate);
        }
        void step(int n = 1) {
            for (int i = 0; i < n; ++i) { system.Update(1.0f / 60.0f, 1, &temp, &jobs); }
        }
    };
}

static yr::vec3 toYr(Vec3Arg v) { return yr::vec3(v.GetX(), v.GetY(), v.GetZ()); }

// ---------------------------------------------------------------- 좌표 부호

static void testSigns() {
    World w(64);
    // 1) 각속도 적분: +Y 둘레 ω 로 t 초 뒤의 자세가 엔진 quat::rotation(+Y, ωt) 와 같은 쪽(+Z 가 +X 로 — 위에서 보면 시계)
    {
        const BodyID id = w.add(new SphereShape(0.5f), RVec3(0, 10, 0), EMotionType::Dynamic);
        w.bodies().SetGravityFactor(id, 0.0f);
        w.bodies().SetAngularVelocity(id, Vec3(0.0f, 1.0f, 0.0f));
        MotionProperties* mp = nullptr;
        {
            BodyLockWrite lock(w.system.GetBodyLockInterface(), id);
            if (lock.Succeeded()) { mp = lock.GetBody().GetMotionProperties(); mp->SetAngularDamping(0.0f); }
        }
        w.step(30);   // 0.5 초
        const Quat q = w.bodies().GetRotation(id);
        const yr::vec3 joltFwd = toYr(q * Vec3(0, 0, 1));
        const yr::vec3 yrFwd = yr::quat::rotation(yr::vec3(0, 1, 0), 0.5f).rotate(yr::vec3(0, 0, 1));
        std::printf("  angular +Y 0.5 rad: jolt fwd (%.4f, %.4f, %.4f), engine fwd (%.4f, %.4f, %.4f)\n", joltFwd.x, joltFwd.y, joltFwd.z, yrFwd.x, yrFwd.y,
                    yrFwd.z);
        CHECK(near(joltFwd.x, yrFwd.x, 2e-3f) && near(joltFwd.y, yrFwd.y, 2e-3f) && near(joltFwd.z, yrFwd.z, 2e-3f));
        CHECK(joltFwd.x > 0.4f);   // 앞(+Z)이 오른쪽(+X)으로
        w.bodies().RemoveBody(id);
        w.bodies().DestroyBody(id);
    }
    // 2) 힘점 토크: 중심에서 +X 로 1 m 떨어진 곳에 +Z 힘 → 각가속도 부호가 엔진 외적 r × F 와 같음
    {
        const BodyID id = w.add(new BoxShape(Vec3(1, 1, 1)), RVec3(0, 10, 0), EMotionType::Dynamic);
        w.bodies().SetGravityFactor(id, 0.0f);
        const RVec3 com = w.bodies().GetCenterOfMassPosition(id);
        w.bodies().AddForce(id, Vec3(0, 0, 100), com + Vec3(1, 0, 0));
        w.step(1);
        const yr::vec3 omega = toYr(w.bodies().GetAngularVelocity(id));
        const yr::vec3 torque = yr::vec3(1, 0, 0).cross(yr::vec3(0, 0, 100));
        std::printf("  torque r(+X) x F(+Z): engine cross (%.1f, %.1f, %.1f), jolt omega (%.4f, %.4f, %.4f)\n", torque.x, torque.y, torque.z, omega.x, omega.y,
                    omega.z);
        CHECK(torque.y < 0.0f && omega.y < 0.0f && near(omega.x, 0.0f, 1e-5f) && near(omega.z, 0.0f, 1e-5f));
        w.bodies().RemoveBody(id);
        w.bodies().DestroyBody(id);
    }
    // 3) 엔진 앞면(위에서 보아 시계) 바닥 삼각형: Jolt 법선 = (v1 - v0) × (v2 - v0) = +Y, 뒷면 무시 레이가 위에서 맞음·아래서 못 맞음
    {
        TriangleList tris;
        tris.push_back(Triangle(Float3(-5, 0, -5), Float3(-5, 0, 5), Float3(5, 0, -5)));
        MeshShapeSettings ms(tris);
        const ShapeSettings::ShapeResult r = ms.Create();
        CHECK(r.IsValid());
        const BodyID id = w.add(r.Get(), RVec3(0, 0, 0), EMotionType::Static);
        w.system.OptimizeBroadPhase();
        RayCastSettings rs;
        rs.mBackFaceModeTriangles = EBackFaceMode::IgnoreBackFaces;
        AllHitCollisionCollector<CastRayCollector> down, up;
        w.system.GetNarrowPhaseQuery().CastRay(RRayCast(RVec3(-2, 3, -2), Vec3(0, -6, 0)), rs, down);
        w.system.GetNarrowPhaseQuery().CastRay(RRayCast(RVec3(-2, -3, -2), Vec3(0, 6, 0)), rs, up);
        Vec3 n = Vec3::sZero();
        if (down.HadHit()) {
            BodyLockRead lock(w.system.GetBodyLockInterface(), id);
            if (lock.Succeeded()) {
                n = lock.GetBody().GetWorldSpaceSurfaceNormal(down.mHits[0].mSubShapeID2, RVec3(-2, 0, -2));
            }
        }
        std::printf("  mesh (engine front, clockwise from above): ray down hits %d, ray up hits %d, normal (%.3f, %.3f, %.3f)\n", int(down.mHits.size()),
                    int(up.mHits.size()), n.GetX(), n.GetY(), n.GetZ());
        CHECK(down.mHits.size() == 1 && up.mHits.empty() && n.GetY() > 0.99f);
        w.bodies().RemoveBody(id);
        w.bodies().DestroyBody(id);
    }
    // 4) 볼록 껍질: 점 순서와 무관하게 면 법선이 바깥(윗면 +Y, 옆면 +X)
    {
        Array<Vec3> pts = { Vec3(1, 1, 1), Vec3(-1, -1, -1), Vec3(1, -1, 1), Vec3(-1, 1, -1), Vec3(1, 1, -1), Vec3(-1, -1, 1), Vec3(1, -1, -1), Vec3(-1, 1, 1) };
        ConvexHullShapeSettings hs(pts, 0.0f);
        const ShapeSettings::ShapeResult r = hs.Create();
        CHECK(r.IsValid());
        const Vec3 top = r.Get()->GetSurfaceNormal(SubShapeID(), Vec3(0.2f, 1.0f, 0.1f));
        const Vec3 side = r.Get()->GetSurfaceNormal(SubShapeID(), Vec3(1.0f, 0.1f, -0.2f));
        std::printf("  convex hull normals: top (%.3f, %.3f, %.3f), side (%.3f, %.3f, %.3f)\n", top.GetX(), top.GetY(), top.GetZ(), side.GetX(), side.GetY(),
                    side.GetZ());
        CHECK(top.GetY() > 0.99f && side.GetX() > 0.99f);
    }
    // 5) CharacterVirtual(위 +Y): 바닥 위에 떨어져 서고 땅 법선이 +Y
    {
        const BodyID floor = w.add(new BoxShape(Vec3(20, 0.5f, 20)), RVec3(0, -0.5f, 0), EMotionType::Static);
        w.system.OptimizeBroadPhase();
        CharacterVirtualSettings cs;
        cs.mShape = new CapsuleShape(0.5f, 0.3f);
        cs.mUp = Vec3(0, 1, 0);
        cs.mSupportingVolume = Plane(Vec3::sAxisY(), -0.3f);
        Ref<CharacterVirtual> ch = new CharacterVirtual(&cs, RVec3(0, 2, 0), Quat::sIdentity(), 0, &w.system);
        Vec3 v = Vec3::sZero();
        const ObjectLayer layer = ObjectLayerPairFilterMask::sGetObjectLayer(GROUP_MOVING, GROUP_MOVING | GROUP_STATIC);
        for (int i = 0; i < 120; ++i) {
            v += w.system.GetGravity() * (1.0f / 60.0f);
            if (ch->GetGroundState() == CharacterBase::EGroundState::OnGround) { v = Vec3::sZero(); }
            ch->SetLinearVelocity(v);
            ch->Update(1.0f / 60.0f, w.system.GetGravity(), w.system.GetDefaultBroadPhaseLayerFilter(layer), w.system.GetDefaultLayerFilter(layer), {}, {},
                       w.temp);
        }
        const Vec3 gn = ch->GetGroundNormal();
        const RVec3 p = ch->GetPosition();
        std::printf("  character: ground state %d, position y %.3f, ground normal (%.3f, %.3f, %.3f)\n", int(ch->GetGroundState()), float(p.GetY()), gn.GetX(),
                    gn.GetY(), gn.GetZ());
        CHECK(ch->GetGroundState() == CharacterBase::EGroundState::OnGround && gn.GetY() > 0.99f && near(float(p.GetY()), 0.8f, 0.05f));
        w.bodies().RemoveBody(floor);
        w.bodies().DestroyBody(floor);
    }
}

// ---------------------------------------------------------------- 걸러내기 비트 수

static void testFilterBits() {
    std::printf("  object layer bits %d: category·mask %u bits each\n", int(JPH_OBJECT_LAYER_BITS), unsigned(ObjectLayerPairFilterMask::cNumBits));
    CHECK(ObjectLayerPairFilterMask::cNumBits == JPH_OBJECT_LAYER_BITS / 2);
    ObjectLayerPairFilterMask f;
    const uint32_t top = 1u << (ObjectLayerPairFilterMask::cNumBits - 1);
    const ObjectLayer a = ObjectLayerPairFilterMask::sGetObjectLayer(top, top), b = ObjectLayerPairFilterMask::sGetObjectLayer(top, 1u);
    CHECK(f.ShouldCollide(a, a) && !f.ShouldCollide(a, b));
}

// ---------------------------------------------------------------- 쌓기 장면: 해시·측정

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = static_cast<const unsigned char*>(p);
    for (size_t i = 0; i < n; ++i) { h = (h ^ b[i]) * 1099511628211ull; }
    return h;
}

/// 상자(1 m) 피라미드 n 개 + 바닥. steps 스텝 뒤 자세 해시, 스텝 평균·최대(ms).
static uint64_t runPyramid(uint32_t n, int steps, double* meanMs, double* maxMs, uint32_t* awake) {
    World w(n + 16);
    w.add(new BoxShape(Vec3(400, 0.5f, 400)), RVec3(0, -0.5f, 0), EMotionType::Static);
    uint32_t base = 1;
    while (base * (base + 1) / 2 < n) { ++base; }
    Ref<Shape> box = new BoxShape(Vec3(0.5f, 0.5f, 0.5f));
    Array<BodyID> ids;
    uint32_t placed = 0;
    for (uint32_t row = 0; row < base && placed < n; ++row) {
        const uint32_t count = base - row;
        for (uint32_t i = 0; i < count && placed < n; ++i, ++placed) {
            ids.push_back(w.add(box, RVec3((float(i) - float(count - 1) * 0.5f) * 1.05f, 0.5f + float(row) * 1.01f, 0.0f), EMotionType::Dynamic));
        }
    }
    w.system.OptimizeBroadPhase();
    double total = 0.0, worst = 0.0;
    for (int i = 0; i < steps; ++i) {
        const yr::TimePoint t0 = yr::TimePoint::now();
        w.step(1);
        const double ms = (yr::TimePoint::now() - t0).seconds() * 1e3;
        total += ms;
        worst = ms > worst ? ms : worst;
    }
    uint64_t h = 1469598103934665603ull;
    for (const BodyID& id : ids) {
        RVec3 p;
        Quat q;
        w.bodies().GetPositionAndRotation(id, p, q);
        const float v[7] = { float(p.GetX()), float(p.GetY()), float(p.GetZ()), q.GetX(), q.GetY(), q.GetZ(), q.GetW() };
        h = fnv(h, v, sizeof v);
    }
    if (meanMs) { *meanMs = total / steps; }
    if (maxMs) { *maxMs = worst; }
    if (awake) { *awake = w.system.GetNumActiveBodies(EBodyType::RigidBody); }
    return h;
}

static void testDeterminism() {
    const uint64_t a = runPyramid(200, 120, nullptr, nullptr, nullptr);
    const uint64_t b = runPyramid(200, 120, nullptr, nullptr, nullptr);
    std::printf("  pyramid 200 x 120 steps pose hash %016llx (%s)\n", static_cast<unsigned long long>(a), VARIANT);
    CHECK(a == b);
}

/// 상자(1 m) 기둥(높이 5) 격자 n 개 + 바닥, 잠들기 끔: 무너지지 않아 결정성 켬/끔 두 판이 같은 접촉 꼴을 풂(시간 견줌용).
/// 300 스텝의 스텝 평균·최대(ms)와 자세 해시.
static uint64_t runStacks(uint32_t n, double* meanMs, double* maxMs) {
    World w(n + 16);
    w.add(new BoxShape(Vec3(400, 0.5f, 400)), RVec3(0, -0.5f, 0), EMotionType::Static);
    Ref<Shape> box = new BoxShape(Vec3(0.5f, 0.5f, 0.5f));
    const uint32_t columns = (n + 4) / 5;
    uint32_t side = 1;
    while (side * side < columns) { ++side; }
    Array<BodyID> ids;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t c = i / 5, level = i % 5;
        const float x = (float(c % side) - float(side - 1) * 0.5f) * 2.0f, z = (float(c / side) - float(side - 1) * 0.5f) * 2.0f;
        ids.push_back(w.add(box, RVec3(x, 0.5f + float(level) * 1.0f, z), EMotionType::Dynamic, Quat::sIdentity(), false));
    }
    w.system.OptimizeBroadPhase();
    double total = 0.0, worst = 0.0;
    constexpr int STEPS = 300;
    for (int i = 0; i < STEPS; ++i) {
        const yr::TimePoint t0 = yr::TimePoint::now();
        w.step(1);
        const double ms = (yr::TimePoint::now() - t0).seconds() * 1e3;
        total += ms;
        worst = ms > worst ? ms : worst;
    }
    uint64_t h = 1469598103934665603ull;
    for (const BodyID& id : ids) {
        RVec3 p;
        Quat q;
        w.bodies().GetPositionAndRotation(id, p, q);
        const float v[7] = { float(p.GetX()), float(p.GetY()), float(p.GetZ()), q.GetX(), q.GetY(), q.GetZ(), q.GetW() };
        h = fnv(h, v, sizeof v);
    }
    *meanMs = total / STEPS;
    *maxMs = worst;
    return h;
}

static void testMeasure() {
    for (const uint32_t n : { 1000u, 5000u }) {
        double best = 1e30, bestMax = 0.0;
        uint64_t h = 0;
        for (int run = 0; run < 3; ++run) {   // 세 번 재어 평균이 가장 낮은 판(다른 일에 덜 방해받은 판)
            double mean = 0.0, worst = 0.0;
            h = runStacks(n, &mean, &worst);
            if (mean < best) { best = mean; bestMax = worst; }
        }
        std::printf("  stacks %u (%s, sleep off, best of 3): step mean %.3f ms max %.3f ms, hash %016llx\n", n, VARIANT, best, bestMax,
                    static_cast<unsigned long long>(h));
    }
}

int runWorldTests(int* checks);

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // 멈춰도 거기까지의 줄이 남게
    RegisterDefaultAllocator();
    Factory::sInstance = new Factory();
    RegisterTypes();
    CHECK(VerifyJoltVersionID());
    std::printf("physics3d: Jolt %d.%d.%d, %s\n", JPH_VERSION_MAJOR, JPH_VERSION_MINOR, JPH_VERSION_PATCH, VARIANT);

    testSigns();
    testFilterBits();
    testDeterminism();
    testMeasure();

    UnregisterTypes();
    delete Factory::sInstance;
    Factory::sInstance = nullptr;
    std::printf("physics3d: jolt %d checks, %d failed\n", g_checks, g_failed);
    int worldChecks = 0;
    const int worldFailed = runWorldTests(&worldChecks);
    std::printf("physics3d: %d checks, %d failed\n", g_checks + worldChecks, g_failed + worldFailed);
    return (g_failed + worldFailed) ? 1 : 0;
}
