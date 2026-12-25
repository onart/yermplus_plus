#include "yr_physics_world3d_jolt.h"

#include "../core/yr_log.h"
#include "../core/yr_update_priority.h"
#include "../scene/yr_debug_draw3d.h"

#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/IssueReporting.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollidePointResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/ShapeFilter.h>
#include <Jolt/Physics/Collision/SimShapeFilter.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Constraints/ContactConstraintManager.h>
#include <Jolt/Renderer/DebugRendererSimple.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>

// 3D 물리 맥락의 월드·레코드·스텝·질의·이벤트·디버그 그리기(spec-59 PJ2), 발판·캐릭터(PJ4). 부품 등록은 yr_physics_parts3d.cpp.

namespace yr {

    static_assert(int(RigidBody3DType::STATIC) == int(JPH::EMotionType::Static) && int(RigidBody3DType::KINEMATIC) == int(JPH::EMotionType::Kinematic) &&
                  int(RigidBody3DType::DYNAMIC) == int(JPH::EMotionType::Dynamic), "몸 종류 차례가 Jolt 와 같아야 함");
    static_assert(int(CharacterGround3D::ON_GROUND) == int(JPH::CharacterBase::EGroundState::OnGround) &&
                  int(CharacterGround3D::ON_STEEP_GROUND) == int(JPH::CharacterBase::EGroundState::OnSteepGround) &&
                  int(CharacterGround3D::NOT_SUPPORTED) == int(JPH::CharacterBase::EGroundState::NotSupported) &&
                  int(CharacterGround3D::IN_AIR) == int(JPH::CharacterBase::EGroundState::InAir), "땅 상태 차례가 Jolt 와 같아야 함");
#ifdef JPH_DOUBLE_PRECISION
    static_assert(false, "Jolt 는 단정밀도로 짓습니다(DOUBLE_PRECISION 끔)");
#endif

    namespace {
        constexpr uint32_t NO_BODY = 0xFFFFFFFFu;
        /// 모양만의 정적 몸의 사용자 값 표식(모양 레코드 주소 | 1 — 몸 레코드와 가림).
        constexpr uint64_t OWN_BODY_TAG = 1;

        using Body3DRec = detail::PhysicsBody3DRec;
        using Shape3DRec = detail::PhysicsShape3DRec;

        // ---------------------------------------------------------------- Jolt 전역(프로세스에 한 번)

        void joltTrace(const char* format, ...) {
            char buffer[512];
            va_list args;
            va_start(args, format);
            std::vsnprintf(buffer, sizeof buffer, format, args);
            va_end(args);
            LOGWITH("[physics3d] jolt:", static_cast<const char*>(buffer));
        }
#ifdef JPH_ENABLE_ASSERTS
        bool joltAssert(const char* expression, const char* message, const char* file, JPH::uint line) {
            LOGWARN("[physics3d] jolt assert:", expression, message ? message : "", file, uint32_t(line));
            return true;   // 디버거에서 멈춤
        }
#endif

        void registerJolt() {
            static bool done = false;
            if (done) { return; }
            done = true;
            JPH::RegisterDefaultAllocator();
            JPH::Trace = &joltTrace;
            JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = &joltAssert;)
            static JPH::Factory factory;
            JPH::Factory::sInstance = &factory;
            JPH::RegisterTypes();
        }

        // ---------------------------------------------------------------- 셈

        bool finite(const vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

        JPH::RVec3 toR(const vec3& v) { return JPH::RVec3(v.x, v.y, v.z); }

        /// Transform 전역의 강체 자세(위치·열을 직교화한 회전). 없으면 원점·무회전.
        void poseOf(const Transform3D<>* t, vec3* position, quat* rotation) {
            if (!t) {
                *position = vec3(0, 0, 0);
                *rotation = quat();
                return;
            }
            const cmat4 m = t->getGlobalTransform();
            *position = vec3(m._14, m._24, m._34);
            const vec3 c0(m._11, m._21, m._31), c1(m._12, m._22, m._32);
            const float l0 = c0.length();
            if (!(l0 > 0.0f) || !std::isfinite(l0)) { *rotation = quat(); return; }
            const vec3 x = c0 * (1.0f / l0);
            vec3 y = c1 - x * x.dot(c1);
            const float l1 = y.length();
            if (!(l1 > 0.0f) || !std::isfinite(l1)) { *rotation = quat(); return; }
            y = y * (1.0f / l1);
            const vec3 z = x.cross(y);
            *rotation = quat::fromRotation(cmat3(x.x, y.x, z.x, x.y, y.y, z.y, x.z, y.z, z.z)).normal();
        }

        /// 몸 틀(position·rotation)에 견준 t 의 전역 변환(3×4: 열 셋 + 이동). t 가 없으면 단위(월드 좌표 그대로)를 몸 틀로.
        void relativeOf(const Transform3D<>* t, const vec3& position, const quat& rotation, float out[12]) {
            const quat inv = rotation.conjugate();
            vec3 c0(1, 0, 0), c1(0, 1, 0), c2(0, 0, 1), tr(0, 0, 0);
            if (t) {
                const cmat4 m = t->getGlobalTransform();
                c0 = vec3(m._11, m._21, m._31);
                c1 = vec3(m._12, m._22, m._32);
                c2 = vec3(m._13, m._23, m._33);
                tr = vec3(m._14, m._24, m._34);
            }
            c0 = inv.rotate(c0);
            c1 = inv.rotate(c1);
            c2 = inv.rotate(c2);
            tr = inv.rotate(tr - position);
            const vec3 cols[4] = { c0, c1, c2, tr };
            for (int i = 0; i < 4; ++i) {
                out[i * 3 + 0] = cols[i].x;
                out[i * 3 + 1] = cols[i].y;
                out[i * 3 + 2] = cols[i].z;
            }
        }

        bool nearSame(const float a[12], const float b[12]) {
            for (int i = 0; i < 12; ++i) {
                const float tol = 1e-4f * (1.0f + std::fabs(a[i]));
                if (!(std::fabs(a[i] - b[i]) <= tol)) { return false; }
            }
            return true;
        }

        /// 3×4 의 선형 부분 × v.
        vec3 linear(const float r[12], const vec3& v) {
            return vec3(r[0] * v.x + r[3] * v.y + r[6] * v.z, r[1] * v.x + r[4] * v.y + r[7] * v.z, r[2] * v.x + r[5] * v.y + r[8] * v.z);
        }
        vec3 apply(const float r[12], const vec3& p) { return linear(r, p) + vec3(r[9], r[10], r[11]); }

        template<class T, class U> void eraseFrom(Array<T*>& a, const U* p) {
            for (size_t i = 0; i < a.size(); ++i) {
                if (a[i] == p) { a.erase(a.begin() + i); return; }
            }
        }

        const void* transformKey(const Transform3D<>* t) { return static_cast<const detail::TransformNode*>(t); }

        const Shape3DRec* recOf(uint64_t userData) { return reinterpret_cast<const Shape3DRec*>(uintptr_t(userData)); }
        uint64_t userDataOf(const Shape3DRec* r) { return uint64_t(uintptr_t(r)); }

        void releaseShape(void*& shape) {
            if (shape) { static_cast<JPH::Shape*>(shape)->Release(); }
            shape = nullptr;
        }

        /// oneWay 앞쪽 판정(45°).
        constexpr float ONE_WAY_COS = 0.70710678f;
        /// 캐릭터가 접촉을 찾는 거리(Jolt CharacterVirtualSettings 기본 mPredictiveContactDistance 0.1 + mCharacterPadding 0.02 — 바꾸지 않음).
        constexpr float CHARACTER_REACH = 0.12f;
        bool hasOneWay(const Shape3DRec* s) { return s && (s->oneWayWorld.x != 0.0f || s->oneWayWorld.y != 0.0f || s->oneWayWorld.z != 0.0f); }
        bool isZero(const vec3& v) { return v.x == 0.0f && v.y == 0.0f && v.z == 0.0f; }
        /// 이 모양이 붙은 몸·캐릭터의 스텝 이동 어림.
        float travelOf(const Shape3DRec* s) {
            if (!s) { return 0.0f; }
            if (s->body) { return s->body->stepTravel; }
            return s->character ? s->character->stepTravel : 0.0f;
        }
        /// 발판이 닿은 상대의 열쇠(우리 모양이면 그 레코드 — 메시 삼각형이 바뀌어도 같음, 아니면 몸·모양 날값).
        uint64_t touchOther(const Shape3DRec* r, const JPH::BodyID& body, const JPH::SubShapeID& sub) {
            return r ? uint64_t(uintptr_t(r)) : shapeKeyOf(body, sub);
        }

        /// 모양 짝의 열쇠(몸·모양 둘씩).
        struct PairKey {
            uint32_t body1, sub1, body2, sub2;
            bool operator==(const PairKey& o) const noexcept { return body1 == o.body1 && sub1 == o.sub1 && body2 == o.body2 && sub2 == o.sub2; }
        };
        struct PairKeyHash {
            size_t operator()(const PairKey& k) const noexcept {
                return detail::hashMix((uint64_t(k.body1) << 32 | k.sub1) ^ (uint64_t(k.body2) << 32 | k.sub2) * 0x9E3779B97F4A7C15ull);
            }
        };
        PairKey keyOf(const JPH::SubShapeIDPair& p) {
            return PairKey{ p.GetBody1ID().GetIndexAndSequenceNumber(), p.GetSubShapeID1().GetValue(), p.GetBody2ID().GetIndexAndSequenceNumber(),
                            p.GetSubShapeID2().GetValue() };
        }
        PairKey keyOf(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m) {
            return PairKey{ b1.GetID().GetIndexAndSequenceNumber(), m.mSubShapeID1.GetValue(), b2.GetID().GetIndexAndSequenceNumber(), m.mSubShapeID2.GetValue() };
        }

        /// oneWay 발판이 닿은 상대(발판 레코드, touchOther 값).
        struct TouchKey {
            const Shape3DRec* platform;
            uint64_t other;
            bool operator==(const TouchKey& o) const noexcept { return platform == o.platform && other == o.other; }
        };
        struct TouchKeyHash {
            size_t operator()(const TouchKey& k) const noexcept { return detail::hashMix(uint64_t(uintptr_t(k.platform)) * 0x9E3779B97F4A7C15ull ^ k.other); }
        };
        /// Jolt 모양 짝 하나가 남긴 닿음(두 쪽이 다 oneWay 면 둘 — 아니면 b.platform 은 nullptr).
        struct Touch {
            TouchKey a;
            TouchKey b;
        };

        /// ObjectLayer 표의 한 줄(몸의 모양들 category·mask 의 합, 정지 = 정적 몸).
        struct LayerRow {
            uint32_t category;
            uint32_t mask;
            bool still;
        };
        constexpr JPH::BroadPhaseLayer BP_MOVING(0);
        constexpr JPH::BroadPhaseLayer BP_STILL(1);
    }

    // ---------------------------------------------------------------- 맥락 내부

    struct PhysicsWorld3D::Impl {
        class Stepper final : public Updatee {
        public:
            Stepper(PhysicsWorld3D* w, Duration period) : Updatee(period, PRIORITY_PHYSICS3D), w(w) {}
            void update(Duration) override {
                if (w->running_) { w->step(); }
            }
            PhysicsWorld3D* w;
        };
        class TickEnd final : public Updatee {
        public:
            explicit TickEnd(PhysicsWorld3D* w) : Updatee(Duration::zero(), PRIORITY_PHYSICS3D_TICK), w(w) {}
            void update(Duration) override { w->pools_->tickEvents.clear(); }
            PhysicsWorld3D* w;
        };

        // 넓은 단계 층 둘 + ObjectLayer 표
        class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface {
        public:
            explicit BroadPhaseLayers(const Array<LayerRow>* rows) : rows(rows) {}
            JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
            JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override { return (*rows)[size_t(layer)].still ? BP_STILL : BP_MOVING; }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
            const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override { return layer == BP_STILL ? "still" : "moving"; }
#endif
            const Array<LayerRow>* rows;
        };
        class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
        public:
            explicit ObjectVsBroadPhase(const Array<LayerRow>* rows) : rows(rows) {}
            bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer bp) const override { return !(*rows)[size_t(layer)].still || bp == BP_MOVING; }
            const Array<LayerRow>* rows;
        };
        class LayerPairs final : public JPH::ObjectLayerPairFilter {
        public:
            explicit LayerPairs(const Array<LayerRow>* rows) : rows(rows) {}
            bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
                const LayerRow& x = (*rows)[size_t(a)];
                const LayerRow& y = (*rows)[size_t(b)];
                return (x.category & y.mask) != 0 && (y.category & x.mask) != 0;
            }
            const Array<LayerRow>* rows;
        };
        /// 모양 짝 걸러내기(컴파운드의 층마다 불림 — 사용자 값이 있는 층만 봄).
        class ShapePairs final : public JPH::SimShapeFilter {
        public:
            bool ShouldCollide(const JPH::Body&, const JPH::Shape* s1, const JPH::SubShapeID&, const JPH::Body&, const JPH::Shape* s2,
                               const JPH::SubShapeID&) const override {
                const Shape3DRec* a = recOf(s1->GetUserData());
                const Shape3DRec* b = recOf(s2->GetUserData());
                if (!a || !b) { return true; }
                return (a->material.category & b->material.mask) != 0 && (b->material.category & a->material.mask) != 0;
            }
        };
        /// 질의 걸러내기: 몸 단위(ObjectLayer 표)와 모양 단위.
        class QueryLayers final : public JPH::ObjectLayerFilter {
        public:
            QueryLayers(const Array<LayerRow>* rows, const PhysicsQueryFilter3D& f) : rows(rows), f(f) {}
            bool ShouldCollide(JPH::ObjectLayer layer) const override {
                const LayerRow& x = (*rows)[size_t(layer)];
                return (x.category & f.mask) != 0 && (f.category & x.mask) != 0;
            }
            const Array<LayerRow>* rows;
            PhysicsQueryFilter3D f;
        };
        class QueryShapes final : public JPH::ShapeFilter {
        public:
            explicit QueryShapes(const PhysicsQueryFilter3D& f) : f(f) {}
            bool ShouldCollide(const JPH::Shape* s, const JPH::SubShapeID&) const override {
                const Shape3DRec* r = recOf(s->GetUserData());
                return !r || ((r->material.category & f.mask) != 0 && (f.category & r->material.mask) != 0);
            }
            bool ShouldCollide(const JPH::Shape*, const JPH::SubShapeID&, const JPH::Shape* s, const JPH::SubShapeID& id) const override {
                return ShouldCollide(s, id);
            }
            PhysicsQueryFilter3D f;
        };

        /// 접촉 콜백이 모은 날 이벤트(ECS 를 만지지 않음 — 스텝 뒤 우리 꼴로 옮김).
        struct RawEvent {
            PhysicsEvent3DKind kind;
            JPH::BodyID body1, body2;
            JPH::SubShapeID sub1, sub2;
            const Shape3DRec* a;
            const Shape3DRec* b;
            vec3 point;
            vec3 normal;
            float strength;
        };
        /// 시작 이벤트를 남긴 모양 짝(끝 이벤트를 위해 — 모양 레코드가 지워지면 a·b 를 비움).
        struct Tracked {
            const Shape3DRec* a;
            const Shape3DRec* b;
            bool sensor;
            bool swapped;   // 센서가 2 쪽이라 A·B 를 바꿈
        };

        class Listener final : public JPH::ContactListener {
        public:
            explicit Listener(Impl* impl) : impl(impl) {}

            /// 한 방향 발판 거르기(축 8 — 새 접촉마다, 연속 충돌도). 몸 짝 캐시는 oneWay 몸에서 스텝마다 무효라 닿아 있는 짝도 매번 옴.
            JPH::ValidateResult OnContactValidate(const JPH::Body& b1, const JPH::Body& b2, JPH::RVec3Arg, const JPH::CollideShapeResult& c) override {
                const Shape3DRec* r1 = recOf(b1.GetShape()->GetSubShapeUserData(c.mSubShapeID1));
                const Shape3DRec* r2 = recOf(b2.GetShape()->GetSubShapeUserData(c.mSubShapeID2));
                const bool o1 = hasOneWay(r1), o2 = hasOneWay(r2);
                if (!o1 && !o2) { return JPH::ValidateResult::AcceptContact; }
                const vec3 n = fromJolt(c.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero()));   // 1 → 2(2 를 빼낼 쪽)
                const float depth = c.mPenetrationDepth;
                if (o1) {
                    const uint64_t other = touchOther(r2, b2.GetID(), c.mSubShapeID2);
                    if (impl->oneWayDrops(r1, r2 ? r2->body : nullptr, r2 ? r2->character : nullptr, n, depth, impl->touchCount.find(TouchKey{ r1, other }) != nullptr,
                                          travelOf(r2))) {
                        return JPH::ValidateResult::RejectContact;
                    }
                }
                if (o2) {
                    const uint64_t other = touchOther(r1, b1.GetID(), c.mSubShapeID1);
                    if (impl->oneWayDrops(r2, r1 ? r1->body : nullptr, r1 ? r1->character : nullptr, vec3(-n.x, -n.y, -n.z), depth,
                                          impl->touchCount.find(TouchKey{ r2, other }) != nullptr, travelOf(r1))) {
                        return JPH::ValidateResult::RejectContact;
                    }
                }
                return JPH::ValidateResult::AcceptContact;
            }

            /// 받은 접촉이 oneWay 발판에 닿음(다음 스텝의 깊이 면제 — 떨어질 때 OnContactRemoved 가 지움, 잠든 몸은 닿은 채 남음).
            void touch(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, const Shape3DRec* r1, const Shape3DRec* r2) {
                const bool o1 = hasOneWay(r1), o2 = hasOneWay(r2);
                if (!o1 && !o2) { return; }
                const PairKey key = keyOf(b1, b2, m);
                if (impl->touchPairs.find(key)) { return; }
                Touch t{ TouchKey{ nullptr, 0 }, TouchKey{ nullptr, 0 } };
                if (o1) { t.a = TouchKey{ r1, touchOther(r2, b2.GetID(), m.mSubShapeID2) }; }
                if (o2) { (o1 ? t.b : t.a) = TouchKey{ r2, touchOther(r1, b1.GetID(), m.mSubShapeID1) }; }
                impl->touchPairs[key] = t;
                ++impl->touchCount[t.a];
                if (t.b.platform) { ++impl->touchCount[t.b]; }
            }

            void settings(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, JPH::ContactSettings& s, const Shape3DRec* r1,
                          const Shape3DRec* r2) {
                if ((r1 && r1->material.sensor) || (r2 && r2->material.sensor)) { s.mIsSensor = true; }
                // 표면 속도(컨베이어): 2 의 표면 속도 − 1 의 표면 속도(월드), 법선 성분은 버림
                const bool t1 = r1 && (r1->tangentBody.x != 0.0f || r1->tangentBody.y != 0.0f || r1->tangentBody.z != 0.0f);
                const bool t2 = r2 && (r2->tangentBody.x != 0.0f || r2->tangentBody.y != 0.0f || r2->tangentBody.z != 0.0f);
                if (t1 || t2) {
                    JPH::Vec3 v = JPH::Vec3::sZero();
                    if (t2) { v += b2.GetRotation() * toJolt(r2->tangentBody); }
                    if (t1) { v -= b1.GetRotation() * toJolt(r1->tangentBody); }
                    const JPH::Vec3 n = m.mWorldSpaceNormal;
                    v -= n * n.Dot(v);
                    s.mRelativeLinearSurfaceVelocity = v;
                }
            }

            void OnContactAdded(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, JPH::ContactSettings& s) override {
                const Shape3DRec* r1 = recOf(b1.GetShape()->GetSubShapeUserData(m.mSubShapeID1));
                const Shape3DRec* r2 = recOf(b2.GetShape()->GetSubShapeUserData(m.mSubShapeID2));
                settings(b1, b2, m, s, r1, r2);
                touch(b1, b2, m, r1, r2);
                if (!r1 || !r2) { return; }   // 우리 층이 만들지 않은 몸(Jolt 직접 길)
                const bool sensor1 = r1->material.sensor, sensor2 = r2->material.sensor;
                const PairKey key = keyOf(b1, b2, m);
                if (sensor1 || sensor2) {
                    // 센서끼리는 감지하지 않음, 센서 쪽·상대 쪽이 다 sensorEvents 를 켜야 함
                    if ((sensor1 && sensor2) || !r1->material.sensorEvents || !r2->material.sensorEvents) { return; }
                    const bool swapped = !sensor1;
                    RawEvent e{ PhysicsEvent3DKind::SENSOR_BEGIN, swapped ? b2.GetID() : b1.GetID(), swapped ? b1.GetID() : b2.GetID(),
                                swapped ? m.mSubShapeID2 : m.mSubShapeID1, swapped ? m.mSubShapeID1 : m.mSubShapeID2, swapped ? r2 : r1,
                                swapped ? r1 : r2, vec3(0, 0, 0), vec3(0, 0, 0), 0.0f };
                    impl->sensorBegins.pushBack(e);
                    impl->tracked[key] = Tracked{ e.a, e.b, true, swapped };
                    return;
                }
                if (r1->character || r2->character) { return; }   // 캐릭터 안쪽 몸: 몸 접촉 이벤트는 캐릭터 접촉에서(머리말 「캐릭터」)
                const bool contact = r1->material.contactEvents || r2->material.contactEvents;
                const bool hit = r1->material.hitEvents || r2->material.hitEvents;
                if (!contact && !hit) { return; }
                const JPH::RVec3 p = m.GetWorldSpaceContactPointOn1(0);
                const JPH::Vec3 n = m.mWorldSpaceNormal;
                const float speed = (b1.GetPointVelocity(p) - b2.GetPointVelocity(p)).Dot(n);
                RawEvent e{ PhysicsEvent3DKind::CONTACT_BEGIN, b1.GetID(), b2.GetID(), m.mSubShapeID1, m.mSubShapeID2, r1, r2,
                            vec3(float(p.GetX()), float(p.GetY()), float(p.GetZ())), fromJolt(n), speed };
                if (contact) {
                    impl->begins.pushBack(e);
                    impl->tracked[key] = Tracked{ r1, r2, false, false };
                }
                if (hit && speed >= impl->hitThreshold) {
                    e.kind = PhysicsEvent3DKind::HIT;
                    impl->hits.pushBack(e);
                }
            }

            void OnContactPersisted(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, JPH::ContactSettings& s) override {
                const Shape3DRec* r1 = recOf(b1.GetShape()->GetSubShapeUserData(m.mSubShapeID1));
                const Shape3DRec* r2 = recOf(b2.GetShape()->GetSubShapeUserData(m.mSubShapeID2));
                settings(b1, b2, m, s, r1, r2);
                touch(b1, b2, m, r1, r2);
            }

            void OnContactRemoved(const JPH::SubShapeIDPair& pair) override {
                const PairKey key = keyOf(pair);
                impl->untouch(key);
                Tracked* t = impl->tracked.find(key);
                if (!t) { return; }
                RawEvent e{ t->sensor ? PhysicsEvent3DKind::SENSOR_END : PhysicsEvent3DKind::CONTACT_END,
                            t->swapped ? pair.GetBody2ID() : pair.GetBody1ID(), t->swapped ? pair.GetBody1ID() : pair.GetBody2ID(),
                            t->swapped ? pair.GetSubShapeID2() : pair.GetSubShapeID1(), t->swapped ? pair.GetSubShapeID1() : pair.GetSubShapeID2(),
                            t->a, t->b, vec3(0, 0, 0), vec3(0, 0, 0), 0.0f };
                (t->sensor ? impl->sensorEnds : impl->ends).pushBack(e);
                impl->tracked.erase(key);
            }

            Impl* impl;
        };

        /// Jolt 디버그 렌더러 → DebugDraw3D(프로세스에 하나 — Jolt 가 sInstance 하나만 받음, 그릴 때 target 을 바꿔 끼움).
        class DrawBridge final : public JPH::DebugRendererSimple {
        public:
            void DrawLine(JPH::RVec3Arg a, JPH::RVec3Arg b, JPH::ColorArg c) override {
                if (target) { target->line(vec3(float(a.GetX()), float(a.GetY()), float(a.GetZ())), vec3(float(b.GetX()), float(b.GetY()), float(b.GetZ())), c.GetUInt32()); }
            }
            void DrawTriangle(JPH::RVec3Arg a, JPH::RVec3Arg b, JPH::RVec3Arg c, JPH::ColorArg color, ECastShadow) override {
                if (target) {
                    target->triangle(vec3(float(a.GetX()), float(a.GetY()), float(a.GetZ())), vec3(float(b.GetX()), float(b.GetY()), float(b.GetZ())),
                                     vec3(float(c.GetX()), float(c.GetY()), float(c.GetZ())), color.GetUInt32());
                }
            }
            void DrawText3D(JPH::RVec3Arg, const JPH::string_view&, JPH::ColorArg, float) override {}
            DebugDraw3D* target = nullptr;
        };
        static DrawBridge& bridge() {
            static DrawBridge b;
            return b;
        }

        /// 캐릭터 접촉(축 7·8): 발판 거르기·다른 캐릭터의 안쪽 몸 무시·접촉 이벤트. 캐릭터 갱신(tick 스레드) 안에서 불림.
        class CharacterListener final : public JPH::CharacterContactListener {
        public:
            explicit CharacterListener(Impl* impl) : impl(impl) {}

            static detail::PhysicsCharacter3DRec* charOf(const JPH::CharacterVirtual* c) { return recOf(c->GetUserData() & ~OWN_BODY_TAG)->character; }
            const Shape3DRec* recOfBody(const JPH::BodyID& id, const JPH::SubShapeID& sub) const {
                JPH::BodyLockRead lock(impl->system.GetBodyLockInterfaceNoLock(), id);
                return lock.Succeeded() ? recOf(lock.GetBody().GetShape()->GetSubShapeUserData(sub)) : nullptr;
            }

            bool OnContactValidate(const JPH::CharacterVirtual* character, const JPH::CharacterContact& c) override {
                const Shape3DRec* r = recOfBody(c.mBodyB, c.mSubShapeIDB);
                if (r && r->character) { return false; }   // 다른 캐릭터의 안쪽 몸(캐릭터끼리는 CharacterVsCharacterCollisionSimple)
                // 센서 모양은 막지 않음(우리 센서는 모양마다라 Jolt 몸 센서 표식이 없음 — 감지는 안쪽 몸으로)
                if (r && r->material.sensor) { return false; }
                if (!hasOneWay(r)) { return true; }
                const detail::PhysicsCharacter3DRec* me = charOf(character);
                bool touched = false;
                for (const Shape3DRec* t : me->touching) { touched = touched || t == r; }
                // 법선은 상대 → 캐릭터(= 발판 → 상대), 거리 ≤ 0 이 닿음(음수만큼 침투)
                return !impl->oneWayDrops(r, nullptr, me, fromJolt(c.mContactNormal), -c.mDistance, touched, me->stepTravel);
            }

            void OnContactAdded(const JPH::CharacterVirtual* character, const JPH::CharacterContact& c, JPH::CharacterContactSettings&) override {
                const Shape3DRec* r = recOfBody(c.mBodyB, c.mSubShapeIDB);
                if (!r || c.mIsSensorB || r->material.sensor) { return; }   // 센서 감지는 안쪽 몸으로
                detail::PhysicsCharacter3DRec* me = charOf(character);
                const bool contact = me->shape.material.contactEvents || r->material.contactEvents;
                const bool hit = r->material.hitEvents;
                if (!contact && !hit) { return; }
                const JPH::Vec3 n = -c.mContactNormal;   // 캐릭터(A) → 상대(B)
                const float speed = (character->GetLinearVelocity() - c.mLinearVelocity).Dot(n);
                const JPH::BodyID inner = character->GetInnerBodyID();
                Impl::RawEvent e{ PhysicsEvent3DKind::CONTACT_BEGIN, inner, c.mBodyB, JPH::SubShapeID(), c.mSubShapeIDB, &me->shape, r,
                                  vec3(float(c.mPosition.GetX()), float(c.mPosition.GetY()), float(c.mPosition.GetZ())), fromJolt(n), speed };
                if (contact) {
                    impl->begins.pushBack(e);
                    impl->tracked[PairKey{ inner.GetIndexAndSequenceNumber(), JPH::SubShapeID().GetValue(), c.mBodyB.GetIndexAndSequenceNumber(),
                                           c.mSubShapeIDB.GetValue() }] = Impl::Tracked{ &me->shape, r, false, false };
                }
                if (hit && speed >= impl->hitThreshold) {
                    e.kind = PhysicsEvent3DKind::HIT;
                    impl->hits.pushBack(e);
                }
            }

            void OnContactRemoved(const JPH::CharacterVirtual* character, const JPH::BodyID& body, const JPH::SubShapeID& sub) override {
                const JPH::BodyID inner = character->GetInnerBodyID();
                impl->trackedEnd(PairKey{ inner.GetIndexAndSequenceNumber(), JPH::SubShapeID().GetValue(), body.GetIndexAndSequenceNumber(), sub.GetValue() },
                                 inner, body, JPH::SubShapeID(), sub);
            }

            /// 캐릭터끼리: ID 가 작은 쪽의 갱신만 남김(A = 작은 쪽).
            void OnCharacterContactAdded(const JPH::CharacterVirtual* character, const JPH::CharacterContact& c, JPH::CharacterContactSettings&) override {
                const JPH::CharacterVirtual* other = c.mCharacterB;
                if (!other || !(character->GetID() < other->GetID())) { return; }
                detail::PhysicsCharacter3DRec* me = charOf(character);
                detail::PhysicsCharacter3DRec* you = charOf(other);
                if (!me->shape.material.contactEvents && !you->shape.material.contactEvents) { return; }
                const JPH::Vec3 n = -c.mContactNormal;
                const float speed = (character->GetLinearVelocity() - other->GetLinearVelocity()).Dot(n);
                impl->begins.pushBack(Impl::RawEvent{ PhysicsEvent3DKind::CONTACT_BEGIN, character->GetInnerBodyID(), other->GetInnerBodyID(), JPH::SubShapeID(),
                                                      JPH::SubShapeID(), &me->shape, &you->shape,
                                                      vec3(float(c.mPosition.GetX()), float(c.mPosition.GetY()), float(c.mPosition.GetZ())), fromJolt(n), speed });
                impl->tracked[PairKey{ NO_BODY, character->GetID().GetValue(), NO_BODY, other->GetID().GetValue() }] = Impl::Tracked{ &me->shape, &you->shape, false, false };
            }

            void OnCharacterContactRemoved(const JPH::CharacterVirtual* character, const JPH::CharacterID& other, const JPH::SubShapeID&) override {
                const PairKey key{ NO_BODY, character->GetID().GetValue(), NO_BODY, other.GetValue() };
                // 상대의 안쪽 몸: 상대 캐릭터가 아직 있으면(지웠으면 forget 이 b 를 비움 — shapeB 는 빈 BodyID)
                JPH::BodyID inner;
                const Impl::Tracked* t = impl->tracked.find(key);
                if (t && t->b && t->b->character && t->b->character->character) {
                    inner = static_cast<const JPH::CharacterVirtual*>(t->b->character->character)->GetInnerBodyID();
                }
                impl->trackedEnd(key, character->GetInnerBodyID(), inner, JPH::SubShapeID(), JPH::SubShapeID());
            }

            Impl* impl;
        };

        static float combineFriction(const JPH::Body& b1, const JPH::SubShapeID& s1, const JPH::Body& b2, const JPH::SubShapeID& s2) {
            const Shape3DRec* r1 = recOf(b1.GetShape()->GetSubShapeUserData(s1));
            const Shape3DRec* r2 = recOf(b2.GetShape()->GetSubShapeUserData(s2));
            const float f1 = r1 ? r1->material.friction : b1.GetFriction();
            const float f2 = r2 ? r2->material.friction : b2.GetFriction();
            return std::sqrt(f1 * f2);
        }
        static float combineRestitution(const JPH::Body& b1, const JPH::SubShapeID& s1, const JPH::Body& b2, const JPH::SubShapeID& s2) {
            const Shape3DRec* r1 = recOf(b1.GetShape()->GetSubShapeUserData(s1));
            const Shape3DRec* r2 = recOf(b2.GetShape()->GetSubShapeUserData(s2));
            const float e1 = r1 ? r1->material.restitution : b1.GetRestitution();
            const float e2 = r2 ? r2->material.restitution : b2.GetRestitution();
            return e1 > e2 ? e1 : e2;
        }

        explicit Impl(const Limits& limits)
            : temp(limits.tempBytes), jobs(JPH::cMaxPhysicsJobs), bpLayers(&layers), objectVsBp(&layers), layerPairs(&layers), listener(this),
              characterListener(this) {
            system.Init(limits.maxBodies, 0, limits.maxBodyPairs, limits.maxContactConstraints, bpLayers, objectVsBp, layerPairs);
            speculative = system.GetPhysicsSettings().mSpeculativeContactDistance;
            system.SetContactListener(&listener);
            system.SetSimShapeFilter(&shapePairs);
            system.SetCombineFriction(&combineFriction);
            system.SetCombineRestitution(&combineRestitution);
        }

        /// (category, mask, still) 의 ObjectLayer(없으면 표에 더함 — 줄지 않음).
        JPH::ObjectLayer layerOf(uint32_t category, uint32_t mask, bool still) {
            for (size_t i = 0; i < layers.size(); ++i) {
                const LayerRow& r = layers[i];
                if (r.category == category && r.mask == mask && r.still == still) { return JPH::ObjectLayer(i); }
            }
            layers.pushBack(LayerRow{ category, mask, still });
            return JPH::ObjectLayer(layers.size() - 1);
        }

        /// 모양 레코드가 지워짐: 끝 이벤트를 기다리는 짝과 모은 날 이벤트에서 그 레코드를 비움(끝 이벤트는 valid 없이 나감), 발판 닿음에서 지움.
        void forget(const Shape3DRec* r) {
            for (auto& kv : tracked) {
                if (kv.second.a == r) { kv.second.a = nullptr; }
                if (kv.second.b == r) { kv.second.b = nullptr; }
            }
            Array<PairKey> gone;
            const uint64_t asOther = uint64_t(uintptr_t(r));
            for (auto& kv : touchPairs) {
                const Touch& t = kv.second;
                if (t.a.platform == r || t.a.other == asOther || t.b.platform == r || (t.b.platform && t.b.other == asOther)) { gone.pushBack(kv.first); }
            }
            for (const PairKey& k : gone) { untouch(k); }
            pools->characters.forEach([&](detail::PhysicsCharacter3DRec& c) { eraseFrom(c.touching, r); });
        }

        /// Jolt 모양 짝이 떨어짐: 발판 닿음 셈을 줄임.
        void untouch(const PairKey& key) {
            const Touch* t = touchPairs.find(key);
            if (!t) { return; }
            for (const TouchKey& k : { t->a, t->b }) {
                if (!k.platform) { continue; }
                uint32_t* n = touchCount.find(k);
                if (n && --*n == 0) { touchCount.erase(k); }
            }
            touchPairs.erase(key);
        }

        /// 끝 이벤트(시작을 남긴 짝이면).
        void trackedEnd(const PairKey& key, const JPH::BodyID& body1, const JPH::BodyID& body2, const JPH::SubShapeID& sub1, const JPH::SubShapeID& sub2) {
            Tracked* t = tracked.find(key);
            if (!t) { return; }
            ends.pushBack(RawEvent{ PhysicsEvent3DKind::CONTACT_END, body1, body2, sub1, sub2, t->a, t->b, vec3(0, 0, 0), vec3(0, 0, 0), 0.0f });
            tracked.erase(key);
        }

        /// platform(oneWay 모양)이 상대(몸 ownerBody 나 캐릭터 ownerChar 의 것)와의 접촉을 버려야 하는지. normal 은 발판 → 상대 단위 벡터,
        /// depth 는 침투(양수 = 박힘), touched 는 지난 스텝 끝에 닿아 있었는지(그러면 깊이를 안 봄).
        bool oneWayDrops(const Shape3DRec* platform, const detail::PhysicsBody3DRec* ownerBody, const detail::PhysicsCharacter3DRec* ownerChar, const vec3& normal,
                         float depth, bool touched, float otherTravel) const {
            if (ownerBody || ownerChar) {
                for (const detail::PhysicsWorld3DPools::PassPair& p : pools->passPairs) {
                    if (p.platform == platform && ((ownerBody && p.body == ownerBody) || (ownerChar && p.character == ownerChar))) { return true; }
                }
            }
            if (normal.dot(platform->oneWayWorld) < ONE_WAY_COS) { return true; }
            if (touched) { return false; }
            const float travel = otherTravel + (platform->body ? platform->body->stepTravel : 0.0f);
            return depth > speculative + travel;
        }

        JPH::TempAllocatorImpl temp;
        JPH::JobSystemSingleThreaded jobs;
        Array<LayerRow> layers;
        BroadPhaseLayers bpLayers;
        ObjectVsBroadPhase objectVsBp;
        LayerPairs layerPairs;
        ShapePairs shapePairs;
        Listener listener;
        CharacterListener characterListener;
        JPH::PhysicsSystem system;
        JPH::CharacterVsCharacterCollisionSimple characterPairs;
        float hitThreshold = 1.0f;
        /// Jolt 투기 접촉 거리(oneWay 침투 허용의 바탕).
        float speculative = 0.02f;
        /// 맥락의 풀(passThrough 짝·캐릭터를 콜백이 읽음).
        detail::PhysicsWorld3DPools* pools = nullptr;

        Array<RawEvent> begins, ends, hits, sensorBegins, sensorEnds;
        HashMap<PairKey, Tracked, PairKeyHash> tracked;
        /// oneWay 발판 닿음: Jolt 모양 짝 → 닿음, (발판, 상대) → 짝 수.
        HashMap<PairKey, Touch, PairKeyHash> touchPairs;
        HashMap<TouchKey, uint32_t, TouchKeyHash> touchCount;

        UniquePtr<Stepper> stepper;
        UniquePtr<TickEnd> tickEnd;
    };

    namespace {
        PhysicsWorld3D::Impl* implOf(const detail::PhysicsWorld3DPools* pools) { return static_cast<PhysicsWorld3D::Impl*>(pools->world); }

        /// 이 레코드(모양만의 정적 몸이거나 몸)의 Jolt 몸을 지움.
        void destroyBody(PhysicsWorld3D::Impl& w, uint32_t& id) {
            if (id == NO_BODY) { return; }
            JPH::BodyInterface& bi = w.system.GetBodyInterfaceNoLock();
            const JPH::BodyID b(id);
            if (bi.IsAdded(b)) { bi.RemoveBody(b); }
            bi.DestroyBody(b);
            id = NO_BODY;
        }

        /// 모양들 → 몸의 Jolt 모양(하나면 그 모양 — 자리가 단위가 아니면 RotatedTranslatedShape, 여럿이면 StaticCompoundShape).
        /// 참조 하나를 쥔 것을 돌려줌(실패하면 nullptr).
        JPH::Shape* rootShapeOf(Shape3DRec* const* shapes, size_t count) {
            if (count == 1) {
                const Shape3DRec& s = *shapes[0];
                JPH::Shape* leaf = static_cast<JPH::Shape*>(s.shape);
                const bool identity = s.placePosition.x == 0.0f && s.placePosition.y == 0.0f && s.placePosition.z == 0.0f && s.placeRotation.x == 0.0f &&
                                      s.placeRotation.y == 0.0f && s.placeRotation.z == 0.0f;
                if (identity) {
                    leaf->AddRef();
                    return leaf;
                }
                JPH::RotatedTranslatedShapeSettings settings(toJolt(s.placePosition), toJolt(s.placeRotation), leaf);
                settings.mUserData = userDataOf(&s);
                JPH::ShapeSettings::ShapeResult r = settings.Create();
                if (r.HasError()) { return nullptr; }
                JPH::Shape* root = r.Get().GetPtr();
                root->AddRef();
                return root;
            }
            JPH::StaticCompoundShapeSettings settings;
            for (size_t i = 0; i < count; ++i) {
                const Shape3DRec& s = *shapes[i];
                settings.AddShape(toJolt(s.placePosition), toJolt(s.placeRotation), static_cast<const JPH::Shape*>(s.shape), uint32_t(i));
            }
            JPH::ShapeSettings::ShapeResult r = settings.Create();
            if (r.HasError()) { return nullptr; }
            JPH::Shape* root = r.Get().GetPtr();
            root->AddRef();
            return root;
        }

        /// 모양들 category·mask 의 합, 센서가 있는지.
        void layerBitsOf(Shape3DRec* const* shapes, size_t count, uint32_t* category, uint32_t* mask, bool* sensor) {
            *category = 0;
            *mask = 0;
            *sensor = false;
            for (size_t i = 0; i < count; ++i) {
                *category |= shapes[i]->material.category;
                *mask |= shapes[i]->material.mask;
                *sensor = *sensor || shapes[i]->material.sensor;
            }
        }

        /// 질의 결과의 노드·몸(그 몸의 모양 사용자 값으로).
        void hitOf(const PhysicsWorld3D::Impl& w, const JPH::BodyID& body, const JPH::SubShapeID& sub, PhysicsHit3D* h) {
            h->shape = shapeKeyOf(body, sub);
            JPH::BodyLockRead lock(w.system.GetBodyLockInterfaceNoLock(), body);
            if (!lock.Succeeded()) { return; }
            const Shape3DRec* s = recOf(lock.GetBody().GetShape()->GetSubShapeUserData(sub));
            if (s) {
                h->node = s->node;
                h->body = s->body ? s->body->node : (s->character ? s->node : Entity(nullptr));
            }
        }

        /// 맞음을 (비율, shape 값) 차례로 줄 세움(끼워 넣기).
        void sortHits(Array<PhysicsHit3D>& a) {
            for (size_t i = 1; i < a.size(); ++i) {
                PhysicsHit3D v = std::move(a[i]);
                size_t j = i;
                while (j > 0 && (a[j - 1].fraction > v.fraction || (a[j - 1].fraction == v.fraction && a[j - 1].shape > v.shape))) {
                    a[j] = std::move(a[j - 1]);
                    --j;
                }
                a[j] = std::move(v);
            }
        }

        /// 질의 모양 → Jolt 모양(참조를 쥔 Ref). 맞지 않으면 알리고 빈 Ref.
        JPH::RefConst<JPH::Shape> queryShapeOf(const PhysicsQueryShape3D& q) {
            if (!finite(q.center) || !std::isfinite(q.rotation.x) || !std::isfinite(q.rotation.y) || !std::isfinite(q.rotation.z) || !std::isfinite(q.rotation.w)) {
                YR_DEBUG_ALERT("PhysicsWorld3D 질의: 가운데·회전이 유한하지 않음");
                return nullptr;
            }
            switch (q.kind) {
            case PhysicsQueryShape3D::Kind::SPHERE:
                if (q.radius > 0.0f && std::isfinite(q.radius)) { return new JPH::SphereShape(q.radius); }
                break;
            case PhysicsQueryShape3D::Kind::BOX: {
                const vec3 h = q.halfExtent;
                if (h.x > 0.0f && h.y > 0.0f && h.z > 0.0f && finite(h)) {
                    float r = JPH::cDefaultConvexRadius;
                    const float m = h.x < h.y ? (h.x < h.z ? h.x : h.z) : (h.y < h.z ? h.y : h.z);
                    r = r < m ? r : m;
                    return new JPH::BoxShape(toJolt(h), r);
                }
                break;
            }
            case PhysicsQueryShape3D::Kind::CAPSULE:
                if (q.radius > 0.0f && std::isfinite(q.radius) && q.halfHeight > 0.0f && std::isfinite(q.halfHeight)) {
                    return new JPH::CapsuleShape(q.halfHeight, q.radius);
                }
                break;
            }
            YR_DEBUG_ALERT("PhysicsWorld3D 질의: 질의 모양 크기는 양수 유한", uint32_t(q.kind));
            return nullptr;
        }
    }

    // ---------------------------------------------------------------- 레코드

    void detail::PhysicsWorld3DPools::invalidateEvents(const Entity& node) {
        if (detail::EntityInternal::isEmpty(node)) { return; }
        for (Array<PhysicsEvent3D>* list : { &stepEvents, &tickEvents }) {
            for (PhysicsEvent3D& e : *list) {
                if (e.validA && e.nodeA == node) { e.validA = false; e.nodeA = Entity(nullptr); e.bodyA = Entity(nullptr); }
                if (e.validB && e.nodeB == node) { e.validB = false; e.nodeB = Entity(nullptr); e.bodyB = Entity(nullptr); }
            }
        }
    }

    void detail::PhysicsWorld3DPools::dropPassPairs(const void* owner, const PhysicsShape3DRec* platform) {
        for (size_t i = 0; i < passPairs.size();) {
            const PassPair& p = passPairs[i];
            const bool hit = (owner && (static_cast<const void*>(p.body) == owner || static_cast<const void*>(p.character) == owner)) || (platform && p.platform == platform);
            if (hit) { passPairs.erase(passPairs.begin() + i); }
            else { ++i; }
        }
    }

    void detail::PhysicsWorld3DPools::markDirty(PhysicsBody3DRec* body) {
        if (!body || body->dirty) { return; }
        body->dirty = true;
        dirtyBodies.pushBack(body);
    }

    detail::PhysicsShape3DRec::~PhysicsShape3DRec() {
        if (!pools) { return; }
        if (pending) { eraseFrom(pools->pendingShapes, this); }
        pools->invalidateEvents(node);
        pools->dropPassPairs(nullptr, this);
        if (pools->world) {
            PhysicsWorld3D::Impl& w = *implOf(pools);
            w.forget(this);
            destroyBody(w, ownBody);
        }
        if (body) {
            eraseFrom(body->shapes, this);
            pools->markDirty(body);
        }
        releaseShape(shape);
    }

    detail::PhysicsBody3DRec::~PhysicsBody3DRec() {
        if (!pools) { return; }
        if (dirty) { eraseFrom(pools->dirtyBodies, this); }
        pools->dropPassPairs(this, nullptr);
        if (transform) {
            PhysicsBody3DRec** f = pools->bodyByTransform.find(transformKey(transform));
            if (f && *f == this) { pools->bodyByTransform.erase(transformKey(transform)); }
        }
        // 붙은 모양은 몸과 함께 Jolt 에서 사라집니다. 레코드는 남으니 다음 flush 에 다른 조상·자기 정적 몸으로 다시 붙입니다.
        for (PhysicsShape3DRec* s : shapes) {
            pools->invalidateEvents(s->node);
            s->body = nullptr;
            releaseShape(s->shape);
            if (!s->pending) {
                s->pending = true;
                pools->pendingShapes.pushBack(s);
            }
        }
        shapes.clear();
        if (pools->world) { destroyBody(*implOf(pools), id); }
    }

    detail::PhysicsCharacter3DRec::~PhysicsCharacter3DRec() {
        if (!pools) { return; }
        if (pending) { eraseFrom(pools->pendingCharacters, this); }
        pools->invalidateEvents(node);
        pools->dropPassPairs(this, nullptr);
        if (pools->world && character) {
            PhysicsWorld3D::Impl& w = *implOf(pools);
            w.forget(&shape);
            auto* ch = static_cast<JPH::CharacterVirtual*>(character);
            w.characterPairs.Remove(ch);
            ch->Release();   // 안쪽 몸도 지움
        }
        character = nullptr;
    }

    // ---------------------------------------------------------------- 맥락

    PhysicsWorld3D::PhysicsWorld3D(const Limits& limits) : pools_(makeShared<detail::PhysicsWorld3DPools>()) {
        registerJolt();
        impl_ = makeUnique<Impl>(limits);
        impl_->system.SetGravity(toJolt(gravity_));
        impl_->pools = pools_.get();
        pools_->world = impl_.get();
        impl_->stepper = makeUnique<Impl::Stepper>(this, period_);
        impl_->tickEnd = makeUnique<Impl::TickEnd>(this);
    }

    PhysicsWorld3D::~PhysicsWorld3D() {
        impl_->stepper.reset();
        impl_->tickEnd.reset();
        if (draw_ && Impl::bridge().target == draw_) { Impl::bridge().target = nullptr; }
        // 레코드는 부품이 쥐고 더 살 수 있습니다: 월드를 지우기 전에 핸들을 비워 레코드 소멸자가 Jolt 를 부르지 않게 합니다(Jolt 모양 참조는 놓음).
        pools_->characters.forEach([&](detail::PhysicsCharacter3DRec& c) {
            if (c.character) {
                auto* ch = static_cast<JPH::CharacterVirtual*>(c.character);
                impl_->characterPairs.Remove(ch);
                ch->Release();
            }
            c.character = nullptr;
            c.pending = false;
            c.touching.clear();
        });
        pools_->pendingCharacters.clear();
        pools_->passPairs.clear();
        JPH::BodyInterface& bi = impl_->system.GetBodyInterfaceNoLock();
        pools_->bodies.forEach([&](detail::PhysicsBody3DRec& b) {
            if (b.id != NO_BODY) { bi.RemoveBody(JPH::BodyID(b.id)); bi.DestroyBody(JPH::BodyID(b.id)); }
            b.id = NO_BODY;
            b.shapes.clear();
            b.dirty = false;
            b.placed = false;
        });
        pools_->shapes.forEach([&](detail::PhysicsShape3DRec& s) {
            if (s.ownBody != NO_BODY) { bi.RemoveBody(JPH::BodyID(s.ownBody)); bi.DestroyBody(JPH::BodyID(s.ownBody)); }
            s.ownBody = NO_BODY;
            s.body = nullptr;
            s.pending = false;
            releaseShape(s.shape);
        });
        pools_->pendingShapes.clear();
        pools_->dirtyBodies.clear();
        pools_->bodyByTransform.clear();
        pools_->world = nullptr;
        impl_.reset();
    }

    void* PhysicsWorld3D::handle() const noexcept { return pools_->world ? &impl_->system : nullptr; }

    uint32_t PhysicsWorld3D::objectLayer(uint32_t category, uint32_t mask, bool still) { return uint32_t(impl_->layerOf(category, mask, still)); }

    void PhysicsWorld3D::setGravity(const vec3& g) {
        if (!finite(g)) {
            YR_DEBUG_ALERT("PhysicsWorld3D::setGravity: 유한하지 않음");
            return;
        }
        gravity_ = g;
        impl_->system.SetGravity(toJolt(g));
    }

    bool PhysicsWorld3D::setStepPeriod(Duration period) {
        if (period.nanoseconds() <= 0) {
            YR_DEBUG_ALERT("PhysicsWorld3D::setStepPeriod: 0 보다 커야 함", period.nanoseconds());
            return false;
        }
        period_ = period;
        impl_->stepper = makeUnique<Impl::Stepper>(this, period_);   // 주기를 바꾼 작업으로 다시 등록(첫 실행 = now + period)
        return true;
    }

    bool PhysicsWorld3D::setCollisionSteps(int count) {
        if (count < 1) {
            YR_DEBUG_ALERT("PhysicsWorld3D::setCollisionSteps: 1 이상", count);
            return false;
        }
        collisionSteps_ = count;
        return true;
    }

    bool PhysicsWorld3D::setHitEventThreshold(float speed) {
        if (!(speed >= 0.0f) || !std::isfinite(speed)) {
            YR_DEBUG_ALERT("PhysicsWorld3D::setHitEventThreshold: 0 이상 유한", speed);
            return false;
        }
        hitThreshold_ = speed;
        impl_->hitThreshold = speed;
        return true;
    }

    PhysicsWorld3D::Stats PhysicsWorld3D::stats() const {
        Stats s;
        s.bodies = pools_->bodies.size();
        s.shapes = pools_->shapes.size();
        s.worldBodies = impl_->system.GetNumBodies();
        s.pending = uint32_t(pools_->pendingShapes.size() + pools_->dirtyBodies.size());
        s.steps = steps_;
        s.failures = failures_;
        s.layers = uint32_t(impl_->layers.size());
        s.characters = pools_->characters.size();
        s.passPairs = uint32_t(pools_->passPairs.size());
        return s;
    }

    // ---------------------------------------------------------------- 만들기

    void PhysicsWorld3D::flush() {
        if (!pools_->world) { return; }
        // 모양 먼저(놓인 차례 — 몸 없는 모양은 그 자리에서 자기 정적 몸), 그다음 모양 묶음이 바뀐 몸(바뀐 차례)
        Array<detail::PhysicsShape3DRec*> list = std::move(pools_->pendingShapes);
        pools_->pendingShapes = Array<detail::PhysicsShape3DRec*>();
        for (detail::PhysicsShape3DRec* s : list) {
            s->pending = false;
            // 가장 가까운 조상(자기 노드 포함) 몸: Transform 사슬, 없으면 같은 노드의 몸
            detail::PhysicsBody3DRec* body = nullptr;
            if (s->transform) {
                for (const detail::TransformNode* n = s->transform; n && !body; n = n->getParentNode()) {
                    detail::PhysicsBody3DRec** f = pools_->bodyByTransform.find(static_cast<const void*>(n));
                    if (f && (*f)->placed) { body = *f; }
                }
            }
            else if (!detail::EntityInternal::isEmpty(s->node)) {
                const auto rb = s->node.getComponent<RigidBody3D, NEVER, 0, Reap::MarkCompact>();
                if (rb && rb->rec && rb->rec->placed) { body = rb->rec; }
            }
            s->body = body;
            if (body) { body->shapes.pushBack(s); }
            if (!buildShape(*s)) {
                ++failures_;
                if (body) { eraseFrom(body->shapes, s); s->body = nullptr; }
                continue;
            }
            if (body) { pools_->markDirty(body); }
            else { buildOwnBody(*s); }
        }
        Array<detail::PhysicsBody3DRec*> dirty = std::move(pools_->dirtyBodies);
        pools_->dirtyBodies = Array<detail::PhysicsBody3DRec*>();
        for (detail::PhysicsBody3DRec* b : dirty) {
            b->dirty = false;
            buildBody(*b);
        }
        Array<detail::PhysicsCharacter3DRec*> characters = std::move(pools_->pendingCharacters);
        pools_->pendingCharacters = Array<detail::PhysicsCharacter3DRec*>();
        for (detail::PhysicsCharacter3DRec* c : characters) {
            c->pending = false;
            if (!buildCharacter(*c)) { ++failures_; }
        }
    }

    bool PhysicsWorld3D::buildCharacter(detail::PhysicsCharacter3DRec& c) {
        Impl& w = *impl_;
        // 발이 원점인 캡슐(안쪽 몸도 같은 모양 — 모양 사용자 값은 캐릭터의 모양 레코드)
        JPH::Ref<JPH::Shape> capsule = new JPH::CapsuleShape(c.halfHeight, c.radius);
        capsule->SetUserData(userDataOf(&c.shape));
        JPH::RotatedTranslatedShapeSettings placed(JPH::Vec3(0.0f, c.halfHeight + c.radius, 0.0f), JPH::Quat::sIdentity(), capsule.GetPtr());
        placed.mUserData = userDataOf(&c.shape);
        const JPH::ShapeSettings::ShapeResult shape = placed.Create();
        if (shape.HasError()) {
            LOGWARN("[physics3d] character shape could not be built:", shape.GetError().c_str());
            return false;
        }
        JPH::Ref<JPH::CharacterVirtualSettings> settings = new JPH::CharacterVirtualSettings();
        settings->mShape = shape.Get();
        settings->mInnerBodyShape = shape.Get();
        settings->mInnerBodyLayer = w.layerOf(c.shape.material.category, c.shape.material.mask, false);
        settings->mMaxSlopeAngle = c.maxSlope;
        settings->mMass = c.mass;
        settings->mMaxStrength = c.maxStrength;
        settings->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -c.radius);   // 아래 반구의 닿음만 받쳐 줌
        vec3 p;
        quat q;
        poseOf(c.transform, &p, &q);
        auto* ch = new JPH::CharacterVirtual(settings, toR(p), JPH::Quat::sIdentity(), userDataOf(&c.shape) | OWN_BODY_TAG, &w.system);
        ch->AddRef();
        if (ch->GetInnerBodyID().IsInvalid()) { LOGWARN("[physics3d] character inner body not created (PhysicsWorld3D::Limits::maxBodies)"); }
        ch->SetListener(&w.characterListener);
        ch->SetCharacterVsCharacterCollision(&w.characterPairs);
        w.characterPairs.Add(ch);
        c.character = ch;
        c.position = p;
        c.ground = CharacterGround3D(uint8_t(ch->GetGroundState()));
        return true;
    }

    bool PhysicsWorld3D::buildShape(detail::PhysicsShape3DRec& s) {
        releaseShape(s.shape);
        // 몸 틀: 붙은 몸의 지금 자세(아직 Jolt 몸이 없으면 그 노드 자세), 아니면 이 모양의 노드 자세
        vec3 bp;
        quat bq;
        if (s.body) {
            if (s.body->id != NO_BODY) {
                JPH::RVec3 p;
                JPH::Quat q;
                impl_->system.GetBodyInterfaceNoLock().GetPositionAndRotation(JPH::BodyID(s.body->id), p, q);
                bp = vec3(float(p.GetX()), float(p.GetY()), float(p.GetZ()));
                bq = fromJolt(q);
            }
            else { poseOf(s.body->transform, &bp, &bq); }
        }
        else { poseOf(s.transform, &bp, &bq); }
        relativeOf(s.transform, bp, bq, s.rel);
        const float* r = s.rel;

        // 모양 지역 축(회전 R 의 열)을 변환한 것: 길이 = 축 배율, 직교화 = 몸 틀 안 회전
        vec3 axis[3];
        for (int i = 0; i < 3; ++i) {
            vec3 e(i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f, i == 2 ? 1.0f : 0.0f);
            axis[i] = linear(r, s.rotation.rotate(e));
        }
        const float lx = axis[0].length(), ly = axis[1].length(), lz = axis[2].length();
        quat place;
        {
            bool ok = lx > 0.0f && std::isfinite(lx);
            const vec3 x = ok ? axis[0] * (1.0f / lx) : vec3(1, 0, 0);
            vec3 y = axis[1] - x * x.dot(axis[1]);
            const float ly2 = y.length();
            ok = ok && ly2 > 0.0f && std::isfinite(ly2);
            y = ok ? y * (1.0f / ly2) : vec3(0, 1, 0);
            const vec3 z = x.cross(y);
            place = ok ? quat::fromRotation(cmat3(x.x, y.x, z.x, x.y, y.y, z.y, x.z, y.z, z.z)).normal() : quat();
        }
        s.placePosition = apply(r, s.center);
        s.placeRotation = place;
        // 표면 속도: 모양 지역 축 → 몸 틀 축(스케일 없이)
        s.tangentBody = place.rotate(s.material.tangentSpeed);

        const Collider3DMaterial& m = s.material;
        JPH::ShapeSettings::ShapeResult result;
        bool tried = false;
        switch (s.kind) {
        case Collider3DKind::SPHERE: {
            const float big = lx > ly ? (lx > lz ? lx : lz) : (ly > lz ? ly : lz);
            const float radius = s.radius * big;
            if (!(radius > 0.0f) || !std::isfinite(radius)) { break; }
            JPH::SphereShapeSettings settings(radius);
            settings.mDensity = m.density;
            settings.mUserData = userDataOf(&s);
            result = settings.Create();
            tried = true;
            break;
        }
        case Collider3DKind::BOX: {
            const vec3 h(s.size.x * 0.5f * lx, s.size.y * 0.5f * ly, s.size.z * 0.5f * lz);
            if (!(h.x > 0.0f) || !(h.y > 0.0f) || !(h.z > 0.0f) || !finite(h)) { break; }
            const float least = h.x < h.y ? (h.x < h.z ? h.x : h.z) : (h.y < h.z ? h.y : h.z);
            JPH::BoxShapeSettings settings(toJolt(h), JPH::cDefaultConvexRadius < least ? JPH::cDefaultConvexRadius : least);
            settings.mDensity = m.density;
            settings.mUserData = userDataOf(&s);
            result = settings.Create();
            tried = true;
            break;
        }
        case Collider3DKind::CAPSULE:
        case Collider3DKind::CYLINDER: {
            const float half = s.halfHeight * ly;
            const float radius = s.radius * (lx > lz ? lx : lz);
            if (!(half > 0.0f) || !std::isfinite(half) || !(radius > 0.0f) || !std::isfinite(radius)) { break; }
            if (s.kind == Collider3DKind::CAPSULE) {
                JPH::CapsuleShapeSettings settings(half, radius);
                settings.mDensity = m.density;
                settings.mUserData = userDataOf(&s);
                result = settings.Create();
            }
            else {
                const float least = half < radius ? half : radius;
                JPH::CylinderShapeSettings settings(half, radius, JPH::cDefaultConvexRadius < least ? JPH::cDefaultConvexRadius : least);
                settings.mDensity = m.density;
                settings.mUserData = userDataOf(&s);
                result = settings.Create();
            }
            tried = true;
            break;
        }
        case Collider3DKind::CONVEX_HULL: {
            // 점을 몸 틀로 옮김(스케일·전단 포함) — 자리는 단위
            JPH::Array<JPH::Vec3> points;
            points.reserve(s.points.size());
            bool ok = true;
            for (const vec3& v : s.points) {
                const vec3 p = apply(r, v);
                ok = ok && finite(p);
                points.push_back(toJolt(p));
            }
            if (!ok) { break; }
            s.placePosition = vec3(0, 0, 0);
            s.placeRotation = quat();
            JPH::ConvexHullShapeSettings settings(points);
            settings.mDensity = m.density;
            settings.mUserData = userDataOf(&s);
            result = settings.Create();
            tried = true;
            break;
        }
        case Collider3DKind::MESH: {
            // 고른 단계·부분의 삼각형. 정점은 몸 틀로 옮김(스케일·전단 포함) — 자리는 단위. 동적 몸 아래·convex 면 쓰인 정점의 볼록 껍질.
            const MeshAsset* mesh = s.mesh.get();
            if (!mesh || !mesh->hasCpuCopy()) { break; }
            const float* pos = mesh->cpuPositions();
            const uint32_t* idx = mesh->cpuIndices();
            const uint32_t vertexCount = mesh->vertexCount();
            const uint32_t first = s.part < 0 ? 0u : uint32_t(s.part);
            const uint32_t last = s.part < 0 ? mesh->partCount() : first + 1;
            const bool hull = s.convex || (s.body && s.body->type == RigidBody3DType::DYNAMIC);
            s.placePosition = vec3(0, 0, 0);
            s.placeRotation = quat();
            bool ok = true;
            if (hull) {
                Array<uint8_t> used(vertexCount, uint8_t(0));
                JPH::Array<JPH::Vec3> points;
                for (uint32_t k = first; k < last; ++k) {
                    const MeshPart& part = mesh->part(s.lod, k);
                    for (uint32_t i = part.first; i < part.first + part.count; ++i) {
                        const uint32_t v = idx[i];
                        if (used[v]) { continue; }
                        used[v] = 1;
                        const vec3 p = apply(r, vec3(pos[size_t(v) * 3], pos[size_t(v) * 3 + 1], pos[size_t(v) * 3 + 2]));
                        ok = ok && finite(p);
                        points.push_back(toJolt(p));
                    }
                }
                if (!ok) { break; }
                JPH::ConvexHullShapeSettings settings(points);
                settings.mDensity = m.density;
                settings.mUserData = userDataOf(&s);
                result = settings.Create();
            }
            else {
                JPH::VertexList vertices;
                vertices.reserve(vertexCount);
                for (uint32_t v = 0; v < vertexCount; ++v) {
                    const vec3 p = apply(r, vec3(pos[size_t(v) * 3], pos[size_t(v) * 3 + 1], pos[size_t(v) * 3 + 2]));
                    ok = ok && finite(p);
                    vertices.push_back(JPH::Float3(p.x, p.y, p.z));
                }
                if (!ok) { break; }
                // 뒤집는 변환(행렬식 음수)이면 감김을 바꿔 앞면을 지킴
                const vec3 c0(r[0], r[1], r[2]), c1(r[3], r[4], r[5]), c2(r[6], r[7], r[8]);
                const bool flip = c0.dot(c1.cross(c2)) < 0.0f;
                JPH::IndexedTriangleList triangles;
                for (uint32_t k = first; k < last; ++k) {
                    const MeshPart& part = mesh->part(s.lod, k);
                    for (uint32_t i = part.first; i + 3 <= part.first + part.count; i += 3) {
                        triangles.push_back(flip ? JPH::IndexedTriangle(idx[i], idx[i + 2], idx[i + 1]) : JPH::IndexedTriangle(idx[i], idx[i + 1], idx[i + 2]));
                    }
                }
                if (triangles.empty()) { break; }
                JPH::MeshShapeSettings settings(std::move(vertices), std::move(triangles));
                settings.mUserData = userDataOf(&s);
                result = settings.Create();
            }
            tried = true;
            break;
        }
        case Collider3DKind::HEIGHT_FIELD: {
            // Jolt 높이장은 질량이 없어 동적 몸에 못 붙음
            if (s.body && s.body->type == RigidBody3DType::DYNAMIC) {
                LOGWARN("[physics3d] HeightFieldCollider3D cannot be part of a DYNAMIC body");
                break;
            }
            const vec3 scale(s.heightScale.x * lx, s.heightScale.y * ly, s.heightScale.z * lz);
            const vec3 offset(s.heightOffset.x * lx, s.heightOffset.y * ly, s.heightOffset.z * lz);
            if (!finite(scale) || !finite(offset) || !(scale.x > 0.0f) || !(scale.y > 0.0f) || !(scale.z > 0.0f)) { break; }
            Array<float> samples(s.heights.size());
            for (size_t i = 0; i < s.heights.size(); ++i) { samples[i] = s.heights[i] < s.holeBelow ? JPH::HeightFieldShapeConstants::cNoCollisionValue : s.heights[i]; }
            JPH::HeightFieldShapeSettings settings(samples.data(), toJolt(offset), toJolt(scale), s.samples);
            settings.mUserData = userDataOf(&s);
            result = settings.Create();
            tried = true;
            break;
        }
        }
        if (!tried || result.HasError()) {
            LOGWARN("[physics3d] collider could not be built (non-finite or degenerate transform, or the hull failed); kind:", uint32_t(s.kind),
                    tried ? result.GetError().c_str() : "");
            return false;
        }
        JPH::Shape* leaf = result.Get().GetPtr();
        leaf->AddRef();
        s.shape = leaf;
        return true;
    }

    void PhysicsWorld3D::buildOwnBody(detail::PhysicsShape3DRec& s) {
        JPH::BodyInterface& bi = impl_->system.GetBodyInterfaceNoLock();
        detail::PhysicsShape3DRec* one = &s;
        JPH::Shape* root = rootShapeOf(&one, 1);
        if (!root) {
            ++failures_;
            destroyBody(*impl_, s.ownBody);
            return;
        }
        const JPH::ObjectLayer layer = impl_->layerOf(s.material.category, s.material.mask, true);
        vec3 p;
        quat q;
        poseOf(s.transform, &p, &q);
        if (s.ownBody != NO_BODY) {
            bi.SetShape(JPH::BodyID(s.ownBody), root, false, JPH::EActivation::DontActivate);
            bi.SetObjectLayer(JPH::BodyID(s.ownBody), layer);
            bi.SetPositionAndRotation(JPH::BodyID(s.ownBody), toR(p), toJolt(q), JPH::EActivation::DontActivate);
        }
        else {
            JPH::BodyCreationSettings settings(root, toR(p), toJolt(q), JPH::EMotionType::Static, layer);
            settings.mCollideKinematicVsNonDynamic = s.material.sensor;
            settings.mUserData = userDataOf(&s) | OWN_BODY_TAG;
            const JPH::BodyID id = bi.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
            if (id.IsInvalid()) {
                LOGWARN("[physics3d] body limit reached (PhysicsWorld3D::Limits::maxBodies)");
                ++failures_;
            }
            else { s.ownBody = id.GetIndexAndSequenceNumber(); }
        }
        root->Release();
    }

    void PhysicsWorld3D::buildBody(detail::PhysicsBody3DRec& b) {
        JPH::BodyInterface& bi = impl_->system.GetBodyInterfaceNoLock();
        if (b.shapes.empty()) {
            destroyBody(*impl_, b.id);
            return;
        }
        JPH::Shape* root = rootShapeOf(b.shapes.data(), b.shapes.size());
        if (!root) {
            LOGWARN("[physics3d] compound shape could not be built; shapes:", uint32_t(b.shapes.size()));
            ++failures_;
            destroyBody(*impl_, b.id);
            return;
        }
        uint32_t category = 0, mask = 0;
        bool sensor = false;
        layerBitsOf(b.shapes.data(), b.shapes.size(), &category, &mask, &sensor);
        const JPH::ObjectLayer layer = impl_->layerOf(category, mask, b.type == RigidBody3DType::STATIC);
        if (b.id != NO_BODY) {
            const JPH::BodyID id(b.id);
            bi.SetShape(id, root, b.type == RigidBody3DType::DYNAMIC, b.type == RigidBody3DType::STATIC ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
            bi.SetObjectLayer(id, layer);
            JPH::BodyLockWrite lock(impl_->system.GetBodyLockInterfaceNoLock(), id);
            if (lock.Succeeded()) { lock.GetBody().SetCollideKinematicVsNonDynamic(sensor); }
        }
        else {
            vec3 p;
            quat q;
            poseOf(b.transform, &p, &q);
            JPH::BodyCreationSettings settings(root, toR(p), toJolt(q), JPH::EMotionType(b.type), layer);
            settings.mLinearVelocity = toJolt(b.linearVelocity);
            settings.mAngularVelocity = toJolt(b.angularVelocity);
            settings.mLinearDamping = b.linearDamping;
            settings.mAngularDamping = b.angularDamping;
            settings.mGravityFactor = b.gravityScale;
            if (b.fixedRotation) { settings.mAllowedDOFs = JPH::EAllowedDOFs::TranslationX | JPH::EAllowedDOFs::TranslationY | JPH::EAllowedDOFs::TranslationZ; }
            settings.mMotionQuality = b.bullet ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
            settings.mAllowSleeping = b.allowSleep;
            settings.mCollideKinematicVsNonDynamic = sensor;
            settings.mUserData = uint64_t(uintptr_t(&b));
            const JPH::EActivation activation = b.type != RigidBody3DType::STATIC && b.awake ? JPH::EActivation::Activate : JPH::EActivation::DontActivate;
            const JPH::BodyID id = bi.CreateAndAddBody(settings, activation);
            if (id.IsInvalid()) {
                LOGWARN("[physics3d] body limit reached (PhysicsWorld3D::Limits::maxBodies)");
                ++failures_;
            }
            else {
                b.id = id.GetIndexAndSequenceNumber();
                b.position = p;
                b.rotation = q;
            }
        }
        root->Release();
    }

    // ---------------------------------------------------------------- 스텝

    void PhysicsWorld3D::step() {
        if (!pools_->world) { return; }
        flush();
        Impl& w = *impl_;
        JPH::BodyInterface& bi = w.system.GetBodyInterfaceNoLock();
        const float dt = float(period_.seconds());

        // 1. 정적·키네마틱: Transform → 물리
        pools_->bodies.forEach([&](detail::PhysicsBody3DRec& b) {
            if (b.id == NO_BODY || !b.transform || b.type == RigidBody3DType::DYNAMIC) { return; }
            vec3 p;
            quat q;
            poseOf(b.transform, &p, &q);
            const bool moved = p.x != b.position.x || p.y != b.position.y || p.z != b.position.z || q.x != b.rotation.x || q.y != b.rotation.y ||
                               q.z != b.rotation.z || q.w != b.rotation.w;
            const JPH::BodyID id(b.id);
            if (b.type == RigidBody3DType::KINEMATIC) {
                if (moved || bi.IsActive(id)) { bi.MoveKinematic(id, toR(p), toJolt(q), dt); }   // 멈추면 속도 0 으로 맞춘 뒤 잠듦
            }
            else if (moved) { bi.SetPositionAndRotation(id, toR(p), toJolt(q), JPH::EActivation::DontActivate); }
            b.position = p;
            b.rotation = q;
        });
        // 2. 모양: 자기 정적 몸을 노드에 맞추고, 몸 틀에 견준 변환(스케일)이 바뀌었으면 다시 만듦
        pools_->shapes.forEach([&](detail::PhysicsShape3DRec& s) {
            if (!s.shape) { return; }
            vec3 bp;
            quat bq;
            if (s.body) {
                if (s.body->id == NO_BODY) { return; }
                JPH::RVec3 p;
                JPH::Quat q;
                bi.GetPositionAndRotation(JPH::BodyID(s.body->id), p, q);
                bp = vec3(float(p.GetX()), float(p.GetY()), float(p.GetZ()));
                bq = fromJolt(q);
            }
            else {
                if (s.ownBody == NO_BODY) { return; }
                poseOf(s.transform, &bp, &bq);
                JPH::RVec3 p;
                JPH::Quat q;
                bi.GetPositionAndRotation(JPH::BodyID(s.ownBody), p, q);
                if (float(p.GetX()) != bp.x || float(p.GetY()) != bp.y || float(p.GetZ()) != bp.z || q.GetX() != bq.x || q.GetY() != bq.y ||
                    q.GetZ() != bq.z || q.GetW() != bq.w) {
                    bi.SetPositionAndRotation(JPH::BodyID(s.ownBody), toR(bp), toJolt(bq), JPH::EActivation::DontActivate);
                }
            }
            float rel[12];
            relativeOf(s.transform, bp, bq, rel);
            if (nearSame(rel, s.rel)) { return; }
            pools_->invalidateEvents(s.node);
            if (!buildShape(s)) {
                ++failures_;
                return;
            }
            if (s.body) { pools_->markDirty(s.body); }
            else { buildOwnBody(s); }
        });
        flush();
        w.begins.clear();
        w.ends.clear();
        w.hits.clear();
        w.sensorBegins.clear();
        w.sensorEnds.clear();

        // 3. 발판 값(확인 콜백이 읽음): 몸의 스텝 이동 어림, oneWay 의 월드 법선(몸 틀 견준 변환의 역전치 → 몸 회전), oneWay 몸의 짝 캐시 무효
        pools_->bodies.forEach([&](detail::PhysicsBody3DRec& b) {
            b.stepTravel = 0.0f;
            if (b.id == NO_BODY || b.type == RigidBody3DType::STATIC) { return; }
            b.stepTravel = bi.GetLinearVelocity(JPH::BodyID(b.id)).Length() * dt;
        });
        pools_->shapes.forEach([&](detail::PhysicsShape3DRec& s) {
            s.oneWayWorld = vec3(0, 0, 0);
            const vec3 o = s.material.oneWay;
            const uint32_t id = s.body ? s.body->id : s.ownBody;
            if (!s.shape || isZero(o) || id == NO_BODY) { return; }
            const float* r = s.rel;
            const vec3 c0(r[0], r[1], r[2]), c1(r[3], r[4], r[5]), c2(r[6], r[7], r[8]);
            const float sign = c0.dot(c1.cross(c2)) < 0.0f ? -1.0f : 1.0f;
            const vec3 local = (c1.cross(c2) * o.x + c2.cross(c0) * o.y + c0.cross(c1) * o.z) * sign;
            const vec3 world = fromJolt(bi.GetRotation(JPH::BodyID(id)) * toJolt(local));
            const float len = world.length();
            if (len > 0.0f && std::isfinite(len)) { s.oneWayWorld = world * (1.0f / len); }
            bi.InvalidateContactCache(JPH::BodyID(id));
        });

        // 4. 캐릭터(풀 차례): 땅에 있으면 땅 속도 + jump, 아니면 세로 속도 + 중력, 걸음 → ExtendedUpdate → Transform
        pools_->characters.forEach([&](detail::PhysicsCharacter3DRec& c) {
            auto* ch = static_cast<JPH::CharacterVirtual*>(c.character);
            if (!ch) { return; }
            if (c.transform) {
                vec3 p;
                quat q;
                poseOf(c.transform, &p, &q);
                if (p.x != c.position.x || p.y != c.position.y || p.z != c.position.z) { ch->SetPosition(toR(p)); }   // 게임이 옮김
            }
            ch->UpdateGroundVelocity();
            const vec3 gv = gravity_ * c.gravityScale;
            const JPH::Vec3 g = toJolt(gv);
            const float vy = ch->GetLinearVelocity().GetY();
            const JPH::Vec3 ground = ch->GetGroundVelocity();
            JPH::Vec3 v;
            if (ch->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround && vy - ground.GetY() < 0.1f) {   // 땅에서 멀어지는 중이 아님
                v = ground;
                if (c.jump > 0.0f) { v += JPH::Vec3(0.0f, c.jump, 0.0f); }
            }
            else { v = JPH::Vec3(0.0f, vy, 0.0f); }
            v += g * dt;
            v += toJolt(c.walk);
            c.jump = 0.0f;
            ch->SetLinearVelocity(v);
            c.stepTravel = v.Length() * dt;
            JPH::CharacterVirtual::ExtendedUpdateSettings eu;
            eu.mStickToFloorStepDown = JPH::Vec3(0.0f, -c.stickDown, 0.0f);
            eu.mWalkStairsStepUp = JPH::Vec3(0.0f, c.stepHeight, 0.0f);
            const JPH::ObjectLayer layer = w.layerOf(c.shape.material.category, c.shape.material.mask, false);
            const Impl::QueryShapes shapes(PhysicsQueryFilter3D{ c.shape.material.category, c.shape.material.mask });
            ch->ExtendedUpdate(dt, g, eu, w.system.GetDefaultBroadPhaseLayerFilter(layer), w.system.GetDefaultLayerFilter(layer), JPH::BodyFilter(), shapes, w.temp);
            const JPH::RVec3 np = ch->GetPosition();
            const vec3 p(float(np.GetX()), float(np.GetY()), float(np.GetZ()));
            c.position = p;
            if (c.transform) {
                c.transform->setGlobalPosition(p);
                quat q;
                poseOf(c.transform, &c.position, &q);   // 되읽은 값(부모 변환의 반올림 — 다음 스텝이 옮김으로 보지 않게)
            }
            c.ground = CharacterGround3D(uint8_t(ch->GetGroundState()));
            c.groundNormal = fromJolt(ch->GetGroundNormal());
            c.groundVelocity = fromJolt(ch->GetGroundVelocity());
            c.velocity = fromJolt(ch->GetLinearVelocity());
            c.touching.clear();
            for (const JPH::CharacterContact& k : ch->GetActiveContacts()) {
                if (!k.mHadCollision || k.mWasDiscarded || k.mBodyB.IsInvalid()) { continue; }
                const Shape3DRec* r = w.characterListener.recOfBody(k.mBodyB, k.mSubShapeIDB);
                bool have = !hasOneWay(r);
                for (const Shape3DRec* t : c.touching) { have = have || t == r; }
                if (!have) { c.touching.pushBack(r); }
            }
        });

        // 5. 스텝(접점 그리기는 스텝 동안 Jolt 가 그림)
        const bool drawing = drawFlags_ && draw_;
#ifdef JPH_DEBUG_RENDERER
        if (drawing) {
            draw_->clear();
            Impl::bridge().target = draw_;
            JPH::ContactConstraintManager::sDrawContactManifolds = (drawFlags_ & DRAW_CONTACTS) != 0;   // 접촉 제약마다 다양체(점·법선)
        }
#endif
        const JPH::EPhysicsUpdateError error = w.system.Update(dt, collisionSteps_, &w.temp, &w.jobs);
#ifdef JPH_DEBUG_RENDERER
        JPH::ContactConstraintManager::sDrawContactManifolds = false;
#endif
        if (error != JPH::EPhysicsUpdateError::None) { LOGWARN("[physics3d] step overflow (raise PhysicsWorld3D::Limits); error bits:", uint32_t(error)); }
        ++steps_;

        // 6. 동적: 물리 → Transform(깨어 있는 몸만)
        pools_->bodies.forEach([&](detail::PhysicsBody3DRec& b) {
            if (b.id == NO_BODY || !b.transform || b.type != RigidBody3DType::DYNAMIC) { return; }
            const JPH::BodyID id(b.id);
            if (!bi.IsActive(id)) { return; }
            JPH::RVec3 jp;
            JPH::Quat jq;
            bi.GetPositionAndRotation(id, jp, jq);
            const vec3 p(float(jp.GetX()), float(jp.GetY()), float(jp.GetZ()));
            const quat q = fromJolt(jq);
            if (p.x == b.position.x && p.y == b.position.y && p.z == b.position.z && q.x == b.rotation.x && q.y == b.rotation.y && q.z == b.rotation.z &&
                q.w == b.rotation.w) {
                return;
            }
            Transform3D<>& t = *b.transform;
            // 지역 회전 = (목표 전역 회전 × 지금 전역 회전⁻¹) 을 지금 지역에 곱함(부모가 회전 + 비균일 스케일이면 근사), 그 뒤 전역 위치
            vec3 cp;
            quat cq;
            poseOf(&t, &cp, &cq);
            t.setLocalRotation((q * cq.conjugate() * t.getLocalRotation()).normal());
            t.setGlobalPosition(p);
            b.position = p;
            b.rotation = q;
        });

        // 7. 이벤트: 날 이벤트 → 우리 꼴(시작 → 끝 → hit → 센서 시작 → 끝)
        Array<PhysicsEvent3D>& out = pools_->stepEvents;
        out.clear();
        auto side = [](const Shape3DRec* r, bool* valid, Entity* node, Entity* body) {
            *valid = r != nullptr;
            if (!r) { return; }
            *node = r->node;
            *body = r->body ? r->body->node : (r->character ? r->node : Entity(nullptr));
        };
        for (const Array<Impl::RawEvent>* list : { &w.begins, &w.ends, &w.hits, &w.sensorBegins, &w.sensorEnds }) {
            for (const Impl::RawEvent& raw : *list) {
                PhysicsEvent3D e;
                e.kind = raw.kind;
                e.step = steps_;
                side(raw.a, &e.validA, &e.nodeA, &e.bodyA);
                side(raw.b, &e.validB, &e.nodeB, &e.bodyB);
                e.shapeA = shapeKeyOf(raw.body1, raw.sub1);
                e.shapeB = shapeKeyOf(raw.body2, raw.sub2);
                e.point = raw.point;
                e.normal = raw.normal;
                e.strength = raw.strength;
                out.pushBack(std::move(e));
            }
        }
        for (const PhysicsEvent3D& e : out) { pools_->tickEvents.pushBack(e); }

        // 8. 내려 통과 짝: 몸·캐릭터와 발판의 경계 상자가 떨어졌으면 풂(끈 접촉은 닿음이 아니라 끝 이벤트가 없음). 몸·캐릭터 상자는 접촉을
        //    찾는 거리(몸 = 투기 거리, 캐릭터 = 예측 거리 + 여유)만큼 넓힘 — 얹혀 있던 캐릭터는 여유만큼 떠 있어 상자가 맞닿기만 함
        for (size_t i = 0; i < pools_->passPairs.size();) {
            const detail::PhysicsWorld3DPools::PassPair& p = pools_->passPairs[i];
            bool apart = true;
            JPH::AABox a;
            bool have = false;
            if (p.body && p.body->id != NO_BODY) {
                JPH::BodyLockRead lock(w.system.GetBodyLockInterfaceNoLock(), JPH::BodyID(p.body->id));
                if (lock.Succeeded()) {
                    a = lock.GetBody().GetWorldSpaceBounds();
                    a.ExpandBy(JPH::Vec3::sReplicate(w.speculative));
                    have = true;
                }
            }
            else if (p.character && p.character->character) {
                const auto* ch = static_cast<const JPH::CharacterVirtual*>(p.character->character);
                a = ch->GetShape()->GetWorldSpaceBounds(ch->GetCenterOfMassTransform(), JPH::Vec3::sOne());
                a.ExpandBy(JPH::Vec3::sReplicate(CHARACTER_REACH));
                have = true;
            }
            const uint32_t pid = p.platform->body ? p.platform->body->id : p.platform->ownBody;
            if (have && p.platform->shape && pid != NO_BODY) {
                JPH::BodyLockRead lock(w.system.GetBodyLockInterfaceNoLock(), JPH::BodyID(pid));
                if (lock.Succeeded()) {
                    // 발판 모양 하나의 경계(몸 원점 × 몸 틀 안 자리 × 모양 질량 중심)
                    const auto* leaf = static_cast<const JPH::Shape*>(p.platform->shape);
                    const JPH::Mat44 t = (lock.GetBody().GetWorldTransform() *
                                          JPH::Mat44::sRotationTranslation(toJolt(p.platform->placeRotation), toJolt(p.platform->placePosition)))
                                             .PreTranslated(leaf->GetCenterOfMass());
                    apart = !a.Overlaps(leaf->GetWorldSpaceBounds(t, JPH::Vec3::sOne()));
                }
            }
            if (apart) { pools_->passPairs.erase(pools_->passPairs.begin() + i); }
            else { ++i; }
        }

        // 9. 디버그 그리기
        if (drawing) { drawWorld(false); }
    }

    // ---------------------------------------------------------------- 발판

    bool PhysicsWorld3D::passThrough(const Entity& body, const Entity& platform) {
        flush();
        detail::PhysicsBody3DRec* b = nullptr;
        detail::PhysicsCharacter3DRec* c = nullptr;
        if (!detail::EntityInternal::isEmpty(body)) {
            if (const auto rb = body.getComponent<RigidBody3D, NEVER, 0, Reap::MarkCompact>()) { b = rb->rec; }
            else if (const auto cc = body.getComponent<CharacterController3D, NEVER, 0, Reap::MarkCompact>()) { c = cc->rec; }
        }
        detail::PhysicsShape3DRec* s = nullptr;
        if (!detail::EntityInternal::isEmpty(platform)) {
            if (const auto x1 = platform.getComponent<SphereCollider3D, NEVER, 0, Reap::MarkCompact>()) { s = x1->rec; }
            else if (const auto x2 = platform.getComponent<BoxCollider3D, NEVER, 0, Reap::MarkCompact>()) { s = x2->rec; }
            else if (const auto x3 = platform.getComponent<CapsuleCollider3D, NEVER, 0, Reap::MarkCompact>()) { s = x3->rec; }
            else if (const auto x4 = platform.getComponent<CylinderCollider3D, NEVER, 0, Reap::MarkCompact>()) { s = x4->rec; }
            else if (const auto x5 = platform.getComponent<ConvexHullCollider3D, NEVER, 0, Reap::MarkCompact>()) { s = x5->rec; }
            else if (const auto x6 = platform.getComponent<MeshCollider3D, NEVER, 0, Reap::MarkCompact>()) { s = x6->rec; }
            else if (const auto x7 = platform.getComponent<HeightFieldCollider3D, NEVER, 0, Reap::MarkCompact>()) { s = x7->rec; }
        }
        const bool made = (b && b->id != NO_BODY && b->pools == pools_.get()) || (c && c->character && c->pools == pools_.get());
        if (!made || !s || !s->shape || s->pools != pools_.get()) {
            YR_DEBUG_ALERT("PhysicsWorld3D::passThrough: 이 맥락의 만든 RigidBody3D·CharacterController3D·모양이 아님");
            return false;
        }
        if (isZero(s->material.oneWay)) {
            YR_DEBUG_ALERT("PhysicsWorld3D::passThrough: 발판이 oneWay 모양이 아님");
            return false;
        }
        if (b) { impl_->system.GetBodyInterfaceNoLock().ActivateBody(JPH::BodyID(b->id)); }   // 잠든 몸은 접촉을 다시 보지 않음
        for (const detail::PhysicsWorld3DPools::PassPair& p : pools_->passPairs) {
            if (p.platform == s && p.body == b && p.character == c) { return true; }
        }
        pools_->passPairs.pushBack(detail::PhysicsWorld3DPools::PassPair{ b, c, s });
        return true;
    }

    // ---------------------------------------------------------------- 질의

    bool PhysicsWorld3D::rayCast(const vec3& from, const vec3& to, PhysicsHit3D* out, const PhysicsQueryFilter3D& filter) {
        Array<PhysicsHit3D> all;
        if (!out || rayCastAll(from, to, &all, filter) == 0) { return false; }
        *out = std::move(all[0]);
        return true;
    }

    uint32_t PhysicsWorld3D::rayCastAll(const vec3& from, const vec3& to, Array<PhysicsHit3D>* out, const PhysicsQueryFilter3D& filter) {
        flush();
        if (!out) { return 0; }
        out->clear();
        if (!pools_->world || !finite(from) || !finite(to)) { return 0; }
        Impl& w = *impl_;
        const JPH::RRayCast ray{ toR(from), toJolt(to - from) };
        JPH::RayCastSettings settings;
        JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
        const Impl::QueryLayers layers(&w.layers, filter);
        const Impl::QueryShapes shapes(filter);
        w.system.GetNarrowPhaseQueryNoLock().CastRay(ray, settings, collector, {}, layers, {}, shapes);
        for (const JPH::RayCastResult& r : collector.mHits) {
            PhysicsHit3D h;
            hitOf(w, r.mBodyID, r.mSubShapeID2, &h);
            h.fraction = r.mFraction;
            const JPH::RVec3 p = ray.GetPointOnRay(r.mFraction);
            h.point = vec3(float(p.GetX()), float(p.GetY()), float(p.GetZ()));
            JPH::BodyLockRead lock(w.system.GetBodyLockInterfaceNoLock(), r.mBodyID);
            if (lock.Succeeded()) { h.normal = fromJolt(lock.GetBody().GetWorldSpaceSurfaceNormal(r.mSubShapeID2, p)); }
            out->pushBack(std::move(h));
        }
        sortHits(*out);
        return uint32_t(out->size());
    }

    uint32_t PhysicsWorld3D::overlap(const PhysicsQueryShape3D& shape, Array<PhysicsHit3D>* out, const PhysicsQueryFilter3D& filter) {
        flush();
        if (!out) { return 0; }
        out->clear();
        const JPH::RefConst<JPH::Shape> q = queryShapeOf(shape);
        if (!pools_->world || !q) { return 0; }
        Impl& w = *impl_;
        JPH::CollideShapeSettings settings;
        JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
        const Impl::QueryLayers layers(&w.layers, filter);
        const Impl::QueryShapes shapes(filter);
        const JPH::RMat44 at = JPH::RMat44::sRotationTranslation(toJolt(shape.rotation.normal()), toR(shape.center));
        w.system.GetNarrowPhaseQueryNoLock().CollideShape(q, JPH::Vec3::sOne(), at, settings, JPH::RVec3::sZero(), collector, {}, layers, {}, shapes);
        for (const JPH::CollideShapeResult& r : collector.mHits) {
            const uint64_t key = shapeKeyOf(r.mBodyID2, r.mSubShapeID2);
            bool seen = false;
            for (const PhysicsHit3D& h : *out) { seen = seen || h.shape == key; }
            if (seen) { continue; }
            PhysicsHit3D h;
            hitOf(w, r.mBodyID2, r.mSubShapeID2, &h);
            out->pushBack(std::move(h));
        }
        sortHits(*out);
        return uint32_t(out->size());
    }

    uint32_t PhysicsWorld3D::overlapPoint(const vec3& point, Array<PhysicsHit3D>* out, const PhysicsQueryFilter3D& filter) {
        flush();
        if (!out) { return 0; }
        out->clear();
        if (!pools_->world || !finite(point)) { return 0; }
        Impl& w = *impl_;
        JPH::AllHitCollisionCollector<JPH::CollidePointCollector> collector;
        const Impl::QueryLayers layers(&w.layers, filter);
        const Impl::QueryShapes shapes(filter);
        w.system.GetNarrowPhaseQueryNoLock().CollidePoint(toR(point), collector, {}, layers, {}, shapes);
        for (const JPH::CollidePointResult& r : collector.mHits) {
            PhysicsHit3D h;
            hitOf(w, r.mBodyID, r.mSubShapeID2, &h);
            h.point = point;
            out->pushBack(std::move(h));
        }
        sortHits(*out);
        return uint32_t(out->size());
    }

    uint32_t PhysicsWorld3D::overlapBounds(const vec3& min, const vec3& max, Array<PhysicsHit3D>* out, const PhysicsQueryFilter3D& filter) {
        flush();
        if (!out) { return 0; }
        out->clear();
        if (!pools_->world || !finite(min) || !finite(max) || !(min.x <= max.x) || !(min.y <= max.y) || !(min.z <= max.z)) { return 0; }
        Impl& w = *impl_;
        JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> collector;
        const Impl::QueryLayers layers(&w.layers, filter);
        w.system.GetBroadPhaseQuery().CollideAABox(JPH::AABox(toJolt(min), toJolt(max)), collector, {}, layers);
        for (const JPH::BodyID& id : collector.mHits) {
            PhysicsHit3D h;
            h.shape = shapeKeyOf(id, JPH::SubShapeID());
            JPH::BodyLockRead lock(w.system.GetBodyLockInterfaceNoLock(), id);
            if (lock.Succeeded()) {
                // 몸 사용자 값: 몸 레코드(부품 몸) 또는 아래 비트를 켠 모양 레코드(모양만의 정적 몸)
                const uint64_t ud = lock.GetBody().GetUserData();
                if (ud & OWN_BODY_TAG) {
                    const Shape3DRec* s = recOf(ud & ~OWN_BODY_TAG);
                    h.node = s->node;
                    if (s->character) { h.body = s->node; }   // 캐릭터 안쪽 몸
                }
                else if (ud) {
                    const auto* b = reinterpret_cast<const detail::PhysicsBody3DRec*>(uintptr_t(ud));
                    h.node = b->node;
                    h.body = b->node;
                }
            }
            out->pushBack(std::move(h));
        }
        sortHits(*out);
        return uint32_t(out->size());
    }

    bool PhysicsWorld3D::shapeCast(const PhysicsQueryShape3D& shape, const vec3& translation, PhysicsHit3D* out, const PhysicsQueryFilter3D& filter) {
        flush();
        const JPH::RefConst<JPH::Shape> q = queryShapeOf(shape);
        if (!pools_->world || !out || !q || !finite(translation)) { return false; }
        Impl& w = *impl_;
        const JPH::RShapeCast cast(q, JPH::Vec3::sOne(), JPH::RMat44::sRotationTranslation(toJolt(shape.rotation.normal()), toR(shape.center)), toJolt(translation));
        JPH::ShapeCastSettings settings;
        JPH::AllHitCollisionCollector<JPH::CastShapeCollector> collector;
        const Impl::QueryLayers layers(&w.layers, filter);
        const Impl::QueryShapes shapes(filter);
        w.system.GetNarrowPhaseQueryNoLock().CastShape(cast, settings, JPH::RVec3::sZero(), collector, {}, layers, {}, shapes);
        const JPH::ShapeCastResult* best = nullptr;
        uint64_t bestKey = 0;
        for (const JPH::ShapeCastResult& r : collector.mHits) {
            const uint64_t key = shapeKeyOf(r.mBodyID2, r.mSubShapeID2);
            if (!best || r.mFraction < best->mFraction || (r.mFraction == best->mFraction && key < bestKey)) {
                best = &r;
                bestKey = key;
            }
        }
        if (!best) { return false; }
        PhysicsHit3D h;
        hitOf(w, best->mBodyID2, best->mSubShapeID2, &h);
        h.fraction = best->mFraction;
        h.point = fromJolt(best->mContactPointOn2);
        const JPH::Vec3 axis = best->mPenetrationAxis;
        const float len = axis.Length();
        h.normal = len > 0.0f ? fromJolt(-axis / len) : vec3(0, 0, 0);
        *out = std::move(h);
        return true;
    }

    // ---------------------------------------------------------------- 디버그 그리기

    void PhysicsWorld3D::setDebugDraw(DebugDraw3D* draw, uint32_t flags) {
        if (draw_ && Impl::bridge().target == draw_) { Impl::bridge().target = nullptr; }
        if (!flags || !draw) {
            draw_ = nullptr;
            drawFlags_ = 0;
            return;
        }
        draw_ = draw;
        drawFlags_ = flags;
        debugDrawNow();
    }

    void PhysicsWorld3D::debugDrawNow() {
        if (!drawFlags_ || !draw_ || !pools_->world) { return; }
        flush();
        drawWorld(true);
    }

    void PhysicsWorld3D::drawWorld(bool clear) {
#ifdef JPH_DEBUG_RENDERER
        Impl::DrawBridge& b = Impl::bridge();
        if (clear) { draw_->clear(); }
        b.target = draw_;
        b.SetCameraPos(toR(drawCamera_));
        JPH::BodyManager::DrawSettings settings;
        settings.mDrawShape = (drawFlags_ & (DRAW_SHAPES | DRAW_WIREFRAME)) != 0;
        settings.mDrawShapeWireframe = (drawFlags_ & DRAW_WIREFRAME) != 0;
        settings.mDrawBoundingBox = (drawFlags_ & DRAW_BOUNDS) != 0;
        settings.mDrawCenterOfMassTransform = (drawFlags_ & DRAW_MASS) != 0;
        impl_->system.DrawBodies(settings, &b);
        b.NextFrame();
        b.target = nullptr;
        draw_->commit();
#else
        (void)clear;
#endif
    }

}
