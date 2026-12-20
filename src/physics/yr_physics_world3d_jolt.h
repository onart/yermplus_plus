#ifndef YR_PHYSICS_WORLD3D_JOLT_H_
#define YR_PHYSICS_WORLD3D_JOLT_H_

// 3D 물리의 Jolt 직접 길(spec-59 PJ 축 2). 일상은 yr_physics_world3d.h 의 우리 꼴로, 고급(이음·모터·캐릭터 세부 등)은 이 헤더를 넣고
// 부품·맥락에서 꺼낸 JPH::PhysicsSystem·JPH::BodyID 로 Jolt API 를 직접 부릅니다. 단위·좌표는 우리 꼴과 같습니다(m, 엔진 좌표 그대로).
// 일반 헤더는 이 헤더를 넣지 않으므로 Jolt 는 이것을 넣은 소스에만 보입니다.
//
//   JPH::BodyID body = yr::bodyIdOf(rigidBody);           // 아직 만들지 않았으면 빈 BodyID(다음 스텝 앞이나 world.flush() 뒤에 생김)
//   yr::systemOf(physics)->GetBodyInterfaceNoLock().AddImpulse(body, JPH::Vec3(0, 5, 0));
//
// 스레드: 맥락이 단일 스레드라 NoLock 판 인터페이스(GetBodyInterfaceNoLock·GetBodyLockInterfaceNoLock)를 tick 스레드에서 씁니다.
// 우리 층이 만든 몸·모양의 사용자 값(Body·Shape 의 UserData)은 우리 레코드입니다 — 바꾸지 마십시오(이벤트·질의·걸러내기가 씀).
// 우리 층이 만든 몸을 RemoveBody·DestroyBody 로 직접 지우거나 SetShape·SetObjectLayer·SetMotionType 로 바꾸지 마십시오(부품을 떼거나 다시 놓으면 됨).

#include "yr_physics_world3d.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Collision/Shape/SubShapeID.h>
#include <Jolt/Physics/PhysicsSystem.h>

namespace yr {

    inline JPH::Vec3 toJolt(const vec3& v) noexcept { return JPH::Vec3(v.x, v.y, v.z); }
    inline JPH::Quat toJolt(const quat& q) noexcept { return JPH::Quat(q.x, q.y, q.z, q.w); }
    inline vec3 fromJolt(JPH::Vec3Arg v) noexcept { return vec3(v.GetX(), v.GetY(), v.GetZ()); }
    inline quat fromJolt(JPH::QuatArg q) noexcept { return quat(q.GetX(), q.GetY(), q.GetZ(), q.GetW()); }

    inline JPH::BodyID bodyIdOf(uint32_t raw) noexcept { return JPH::BodyID(raw); }
    /// 이벤트·질의 결과의 shape 값(위 32 비트 BodyID, 아래 32 비트 SubShapeID).
    inline JPH::BodyID bodyIdOfShape(uint64_t shape) noexcept { return JPH::BodyID(uint32_t(shape >> 32)); }
    inline JPH::SubShapeID subShapeIdOf(uint64_t shape) noexcept {
        JPH::SubShapeID id;
        id.SetValue(uint32_t(shape));
        return id;
    }
    inline uint64_t shapeKeyOf(const JPH::BodyID& body, const JPH::SubShapeID& sub) noexcept {
        return (uint64_t(body.GetIndexAndSequenceNumber()) << 32) | uint64_t(sub.GetValue());
    }

    /// 맥락의 PhysicsSystem(월드가 없으면 nullptr).
    inline JPH::PhysicsSystem* systemOf(const PhysicsWorld3D& world) noexcept { return static_cast<JPH::PhysicsSystem*>(world.handle()); }
    /// 몸 부품의 몸(아직 없으면 빈 BodyID).
    inline JPH::BodyID bodyIdOf(const RigidBody3D& body) noexcept { return JPH::BodyID(body.handle()); }
    /// 모양 부품의 Jolt 모양(제 원점, 아직 없으면 nullptr).
    inline const JPH::Shape* shapeOf(const Collider3DBase& collider) noexcept { return static_cast<const JPH::Shape*>(collider.handle()); }
    /// 캐릭터 부품의 CharacterVirtual(아직 없으면 nullptr). 위치·속도는 우리 층이 스텝마다 고쳐 씁니다(SetListener·
    /// SetCharacterVsCharacterCollision 은 바꾸지 마십시오).
    inline JPH::CharacterVirtual* characterOf(const CharacterController3D& c) noexcept { return static_cast<JPH::CharacterVirtual*>(c.handle()); }
    /// 이벤트의 두 모양·질의 결과의 몸.
    inline JPH::BodyID bodyIdOf(const PhysicsHit3D& hit) noexcept { return bodyIdOfShape(hit.shape); }

}

#endif
