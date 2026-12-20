// 생성 파일(tools/yr_scripting --api, spec-51 JR4) — 고치지 말고 다시 생성하십시오(안내는 tools/yr_scripting/yr_scripting_api.h).
// 엔진 모듈 physics3d: 해석 단위가 부를 수 있는 타입·칸·함수와 연결 함수.
#include "../yr_script_api.h"
#include "../../core/yr_type_id.h"
#include "../../physics/yr_physics_world3d.h"

namespace yr {
    constexpr ::yr::ScriptThunk YRSA_0 = ::yr::scriptapi::Thunk<static_cast<::yr::PhysicsQueryShape3D (*)(const ::yr::vec3 &, float)>(&::yr::PhysicsQueryShape3D::sphere)>::get();
    constexpr ::yr::ScriptThunk YRSA_1 = ::yr::scriptapi::Thunk<static_cast<::yr::PhysicsQueryShape3D (*)(const ::yr::vec3 &, const ::yr::vec3 &, const ::yr::quat &)>(&::yr::PhysicsQueryShape3D::box)>::get();
    constexpr ::yr::ScriptThunk YRSA_2 = ::yr::scriptapi::Thunk<static_cast<::yr::PhysicsQueryShape3D (*)(const ::yr::vec3 &, float, float, const ::yr::quat &)>(&::yr::PhysicsQueryShape3D::capsule)>::get();
    constexpr ::yr::ScriptThunk YRSA_3 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::RigidBody3D::*)() const>(&::yr::RigidBody3D::handle)>::get();
    constexpr ::yr::ScriptThunk YRSA_4 = ::yr::scriptapi::Thunk<static_cast<void (::yr::CharacterController3D::*)(const ::yr::vec3 &)>(&::yr::CharacterController3D::setWalk)>::get();
    constexpr ::yr::ScriptThunk YRSA_5 = ::yr::scriptapi::Thunk<static_cast<void (::yr::CharacterController3D::*)(float)>(&::yr::CharacterController3D::jump)>::get();
    constexpr ::yr::ScriptThunk YRSA_6 = ::yr::scriptapi::Thunk<static_cast<::yr::CharacterGround3D (::yr::CharacterController3D::*)() const>(&::yr::CharacterController3D::groundState)>::get();
    constexpr ::yr::ScriptThunk YRSA_7 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::CharacterController3D::*)() const>(&::yr::CharacterController3D::onGround)>::get();
    constexpr ::yr::ScriptThunk YRSA_8 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (::yr::CharacterController3D::*)() const>(&::yr::CharacterController3D::groundNormal)>::get();
    constexpr ::yr::ScriptThunk YRSA_9 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (::yr::CharacterController3D::*)() const>(&::yr::CharacterController3D::groundVelocity)>::get();
    constexpr ::yr::ScriptThunk YRSA_10 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (::yr::CharacterController3D::*)() const>(&::yr::CharacterController3D::velocity)>::get();
    constexpr ::yr::ScriptThunk YRSA_11 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld3D::*)(const ::yr::vec3 &)>(&::yr::PhysicsWorld3D::setGravity)>::get();
    constexpr ::yr::ScriptThunk YRSA_12 = ::yr::scriptapi::Thunk<static_cast<::yr::vec3 (::yr::PhysicsWorld3D::*)() const>(&::yr::PhysicsWorld3D::gravity)>::get();
    constexpr ::yr::ScriptThunk YRSA_13 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::PhysicsWorld3D::*)(::yr::Duration)>(&::yr::PhysicsWorld3D::setStepPeriod)>::get();
    constexpr ::yr::ScriptThunk YRSA_14 = ::yr::scriptapi::Thunk<static_cast<::yr::Duration (::yr::PhysicsWorld3D::*)() const>(&::yr::PhysicsWorld3D::stepPeriod)>::get();
    constexpr ::yr::ScriptThunk YRSA_15 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::PhysicsWorld3D::*)(int)>(&::yr::PhysicsWorld3D::setCollisionSteps)>::get();
    constexpr ::yr::ScriptThunk YRSA_16 = ::yr::scriptapi::Thunk<static_cast<int (::yr::PhysicsWorld3D::*)() const>(&::yr::PhysicsWorld3D::collisionSteps)>::get();
    constexpr ::yr::ScriptThunk YRSA_17 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::PhysicsWorld3D::*)(float)>(&::yr::PhysicsWorld3D::setHitEventThreshold)>::get();
    constexpr ::yr::ScriptThunk YRSA_18 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld3D::*)(bool)>(&::yr::PhysicsWorld3D::setRunning)>::get();
    constexpr ::yr::ScriptThunk YRSA_19 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::PhysicsWorld3D::*)() const>(&::yr::PhysicsWorld3D::running)>::get();
    constexpr ::yr::ScriptThunk YRSA_20 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld3D::*)()>(&::yr::PhysicsWorld3D::step)>::get();
    constexpr ::yr::ScriptThunk YRSA_21 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld3D::*)()>(&::yr::PhysicsWorld3D::flush)>::get();
    constexpr ::yr::ScriptThunk YRSA_22 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld3D::*)()>(&::yr::PhysicsWorld3D::clearTickEvents)>::get();
    constexpr ::yr::ScriptThunk YRSA_23 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::PhysicsWorld3D::*)(const ::yr::Entity &, const ::yr::Entity &)>(&::yr::PhysicsWorld3D::passThrough)>::get();
    constexpr ::yr::ScriptThunk YRSA_24 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::PhysicsWorld3D::*)() const>(&::yr::PhysicsWorld3D::debugDrawFlags)>::get();
    constexpr ::yr::ScriptThunk YRSA_25 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld3D::*)()>(&::yr::PhysicsWorld3D::debugDrawNow)>::get();
    constexpr ::yr::ScriptThunk YRSA_26 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld3D::*)(const ::yr::vec3 &)>(&::yr::PhysicsWorld3D::setDebugDrawCamera)>::get();
    constexpr ::yr::ScriptThunk YRSA_27 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::PhysicsWorld3D::*)(uint32_t, uint32_t, bool)>(&::yr::PhysicsWorld3D::objectLayer)>::get();
}

namespace yr {
    namespace {
    const ::yr::ScriptApiType TYPES[] = {
        { "yr::PhysicsWorld3D", "class", "", sizeof(::yr::PhysicsWorld3D), alignof(::yr::PhysicsWorld3D), ::yr::scriptapi::TypeOf<::yr::PhysicsWorld3D>::ops(), &::yr::typeId<::yr::PhysicsWorld3D>, ::yr::scriptapi::TypeOf<::yr::PhysicsWorld3D>::flags(false) },
        { "yr::RigidBody3DType", "enum", "", sizeof(::yr::RigidBody3DType), alignof(::yr::RigidBody3DType), ::yr::scriptapi::TypeOf<::yr::RigidBody3DType>::ops(), &::yr::typeId<::yr::RigidBody3DType>, ::yr::scriptapi::TypeOf<::yr::RigidBody3DType>::flags(false) },
        { "yr::Collider3DKind", "enum", "", sizeof(::yr::Collider3DKind), alignof(::yr::Collider3DKind), ::yr::scriptapi::TypeOf<::yr::Collider3DKind>::ops(), &::yr::typeId<::yr::Collider3DKind>, ::yr::scriptapi::TypeOf<::yr::Collider3DKind>::flags(false) },
        { "yr::Collider3DMaterial", "struct", "", sizeof(::yr::Collider3DMaterial), alignof(::yr::Collider3DMaterial), ::yr::scriptapi::TypeOf<::yr::Collider3DMaterial>::ops(), &::yr::typeId<::yr::Collider3DMaterial>, ::yr::scriptapi::TypeOf<::yr::Collider3DMaterial>::flags(false) },
        { "yr::CharacterGround3D", "enum", "", sizeof(::yr::CharacterGround3D), alignof(::yr::CharacterGround3D), ::yr::scriptapi::TypeOf<::yr::CharacterGround3D>::ops(), &::yr::typeId<::yr::CharacterGround3D>, ::yr::scriptapi::TypeOf<::yr::CharacterGround3D>::flags(false) },
        { "yr::PhysicsEvent3DKind", "enum", "", sizeof(::yr::PhysicsEvent3DKind), alignof(::yr::PhysicsEvent3DKind), ::yr::scriptapi::TypeOf<::yr::PhysicsEvent3DKind>::ops(), &::yr::typeId<::yr::PhysicsEvent3DKind>, ::yr::scriptapi::TypeOf<::yr::PhysicsEvent3DKind>::flags(false) },
        { "yr::PhysicsEvent3D", "struct", "", sizeof(::yr::PhysicsEvent3D), alignof(::yr::PhysicsEvent3D), ::yr::scriptapi::TypeOf<::yr::PhysicsEvent3D>::ops(), &::yr::typeId<::yr::PhysicsEvent3D>, ::yr::scriptapi::TypeOf<::yr::PhysicsEvent3D>::flags(false) },
        { "yr::PhysicsQueryFilter3D", "struct", "", sizeof(::yr::PhysicsQueryFilter3D), alignof(::yr::PhysicsQueryFilter3D), ::yr::scriptapi::TypeOf<::yr::PhysicsQueryFilter3D>::ops(), &::yr::typeId<::yr::PhysicsQueryFilter3D>, ::yr::scriptapi::TypeOf<::yr::PhysicsQueryFilter3D>::flags(false) },
        { "yr::PhysicsHit3D", "struct", "", sizeof(::yr::PhysicsHit3D), alignof(::yr::PhysicsHit3D), ::yr::scriptapi::TypeOf<::yr::PhysicsHit3D>::ops(), &::yr::typeId<::yr::PhysicsHit3D>, ::yr::scriptapi::TypeOf<::yr::PhysicsHit3D>::flags(false) },
        { "yr::PhysicsQueryShape3D", "struct", "", sizeof(::yr::PhysicsQueryShape3D), alignof(::yr::PhysicsQueryShape3D), ::yr::scriptapi::TypeOf<::yr::PhysicsQueryShape3D>::ops(), &::yr::typeId<::yr::PhysicsQueryShape3D>, ::yr::scriptapi::TypeOf<::yr::PhysicsQueryShape3D>::flags(false) },
        { "yr::RigidBody3D", "struct", "", sizeof(::yr::RigidBody3D), alignof(::yr::RigidBody3D), ::yr::scriptapi::TypeOf<::yr::RigidBody3D>::ops(), &::yr::typeId<::yr::RigidBody3D>, ::yr::scriptapi::TypeOf<::yr::RigidBody3D>::flags(false) },
        { "yr::Collider3DBase", "struct", "", sizeof(::yr::Collider3DBase), alignof(::yr::Collider3DBase), ::yr::scriptapi::TypeOf<::yr::Collider3DBase>::ops(), &::yr::typeId<::yr::Collider3DBase>, ::yr::scriptapi::TypeOf<::yr::Collider3DBase>::flags(false) },
        { "yr::SphereCollider3D", "struct", "", sizeof(::yr::SphereCollider3D), alignof(::yr::SphereCollider3D), ::yr::scriptapi::TypeOf<::yr::SphereCollider3D>::ops(), &::yr::typeId<::yr::SphereCollider3D>, ::yr::scriptapi::TypeOf<::yr::SphereCollider3D>::flags(false) },
        { "yr::BoxCollider3D", "struct", "", sizeof(::yr::BoxCollider3D), alignof(::yr::BoxCollider3D), ::yr::scriptapi::TypeOf<::yr::BoxCollider3D>::ops(), &::yr::typeId<::yr::BoxCollider3D>, ::yr::scriptapi::TypeOf<::yr::BoxCollider3D>::flags(false) },
        { "yr::CapsuleCollider3D", "struct", "", sizeof(::yr::CapsuleCollider3D), alignof(::yr::CapsuleCollider3D), ::yr::scriptapi::TypeOf<::yr::CapsuleCollider3D>::ops(), &::yr::typeId<::yr::CapsuleCollider3D>, ::yr::scriptapi::TypeOf<::yr::CapsuleCollider3D>::flags(false) },
        { "yr::CylinderCollider3D", "struct", "", sizeof(::yr::CylinderCollider3D), alignof(::yr::CylinderCollider3D), ::yr::scriptapi::TypeOf<::yr::CylinderCollider3D>::ops(), &::yr::typeId<::yr::CylinderCollider3D>, ::yr::scriptapi::TypeOf<::yr::CylinderCollider3D>::flags(false) },
        { "yr::ConvexHullCollider3D", "struct", "", sizeof(::yr::ConvexHullCollider3D), alignof(::yr::ConvexHullCollider3D), ::yr::scriptapi::TypeOf<::yr::ConvexHullCollider3D>::ops(), &::yr::typeId<::yr::ConvexHullCollider3D>, ::yr::scriptapi::TypeOf<::yr::ConvexHullCollider3D>::flags(false) },
        { "yr::MeshCollider3D", "struct", "", sizeof(::yr::MeshCollider3D), alignof(::yr::MeshCollider3D), ::yr::scriptapi::TypeOf<::yr::MeshCollider3D>::ops(), &::yr::typeId<::yr::MeshCollider3D>, ::yr::scriptapi::TypeOf<::yr::MeshCollider3D>::flags(false) },
        { "yr::HeightFieldCollider3D", "struct", "", sizeof(::yr::HeightFieldCollider3D), alignof(::yr::HeightFieldCollider3D), ::yr::scriptapi::TypeOf<::yr::HeightFieldCollider3D>::ops(), &::yr::typeId<::yr::HeightFieldCollider3D>, ::yr::scriptapi::TypeOf<::yr::HeightFieldCollider3D>::flags(false) },
        { "yr::CharacterController3D", "struct", "", sizeof(::yr::CharacterController3D), alignof(::yr::CharacterController3D), ::yr::scriptapi::TypeOf<::yr::CharacterController3D>::ops(), &::yr::typeId<::yr::CharacterController3D>, ::yr::scriptapi::TypeOf<::yr::CharacterController3D>::flags(false) },
    };
    const ::yr::ScriptApiField FIELDS[] = {
        { "yr::Collider3DMaterial", "friction", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider3DMaterial*>(o)->friction)); } },
        { "yr::Collider3DMaterial", "restitution", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider3DMaterial*>(o)->restitution)); } },
        { "yr::Collider3DMaterial", "density", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider3DMaterial*>(o)->density)); } },
        { "yr::Collider3DMaterial", "sensor", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider3DMaterial*>(o)->sensor)); } },
        { "yr::Collider3DMaterial", "category", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider3DMaterial*>(o)->category)); } },
        { "yr::Collider3DMaterial", "mask", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider3DMaterial*>(o)->mask)); } },
        { "yr::Collider3DMaterial", "contactEvents", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider3DMaterial*>(o)->contactEvents)); } },
        { "yr::Collider3DMaterial", "hitEvents", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider3DMaterial*>(o)->hitEvents)); } },
        { "yr::Collider3DMaterial", "sensorEvents", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider3DMaterial*>(o)->sensorEvents)); } },
        { "yr::Collider3DMaterial", "tangentSpeed", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider3DMaterial*>(o)->tangentSpeed)); } },
        { "yr::Collider3DMaterial", "oneWay", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider3DMaterial*>(o)->oneWay)); } },
        { "yr::PhysicsEvent3D", "kind", "PhysicsEvent3DKind", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent3D*>(o)->kind)); } },
        { "yr::PhysicsEvent3D", "validA", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent3D*>(o)->validA)); } },
        { "yr::PhysicsEvent3D", "validB", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent3D*>(o)->validB)); } },
        { "yr::PhysicsEvent3D", "nodeA", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent3D*>(o)->nodeA)); } },
        { "yr::PhysicsEvent3D", "nodeB", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent3D*>(o)->nodeB)); } },
        { "yr::PhysicsEvent3D", "bodyA", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent3D*>(o)->bodyA)); } },
        { "yr::PhysicsEvent3D", "bodyB", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent3D*>(o)->bodyB)); } },
        { "yr::PhysicsEvent3D", "point", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent3D*>(o)->point)); } },
        { "yr::PhysicsEvent3D", "normal", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent3D*>(o)->normal)); } },
        { "yr::PhysicsEvent3D", "strength", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent3D*>(o)->strength)); } },
        { "yr::PhysicsQueryFilter3D", "category", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsQueryFilter3D*>(o)->category)); } },
        { "yr::PhysicsQueryFilter3D", "mask", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsQueryFilter3D*>(o)->mask)); } },
        { "yr::PhysicsHit3D", "node", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsHit3D*>(o)->node)); } },
        { "yr::PhysicsHit3D", "body", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsHit3D*>(o)->body)); } },
        { "yr::PhysicsHit3D", "point", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsHit3D*>(o)->point)); } },
        { "yr::PhysicsHit3D", "normal", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsHit3D*>(o)->normal)); } },
        { "yr::PhysicsHit3D", "fraction", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsHit3D*>(o)->fraction)); } },
        { "yr::PhysicsQueryShape3D", "center", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsQueryShape3D*>(o)->center)); } },
        { "yr::PhysicsQueryShape3D", "rotation", "quat", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsQueryShape3D*>(o)->rotation)); } },
        { "yr::PhysicsQueryShape3D", "radius", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsQueryShape3D*>(o)->radius)); } },
        { "yr::PhysicsQueryShape3D", "halfExtent", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsQueryShape3D*>(o)->halfExtent)); } },
        { "yr::PhysicsQueryShape3D", "halfHeight", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsQueryShape3D*>(o)->halfHeight)); } },
        { "yr::RigidBody3D", "type", "RigidBody3DType", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody3D*>(o)->type)); } },
        { "yr::RigidBody3D", "linearVelocity", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody3D*>(o)->linearVelocity)); } },
        { "yr::RigidBody3D", "angularVelocity", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody3D*>(o)->angularVelocity)); } },
        { "yr::RigidBody3D", "linearDamping", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody3D*>(o)->linearDamping)); } },
        { "yr::RigidBody3D", "angularDamping", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody3D*>(o)->angularDamping)); } },
        { "yr::RigidBody3D", "gravityScale", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody3D*>(o)->gravityScale)); } },
        { "yr::RigidBody3D", "fixedRotation", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody3D*>(o)->fixedRotation)); } },
        { "yr::RigidBody3D", "bullet", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody3D*>(o)->bullet)); } },
        { "yr::RigidBody3D", "allowSleep", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody3D*>(o)->allowSleep)); } },
        { "yr::RigidBody3D", "awake", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody3D*>(o)->awake)); } },
        { "yr::Collider3DBase", "material", "Collider3DMaterial", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider3DBase*>(o)->material)); } },
        { "yr::SphereCollider3D", "center", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SphereCollider3D*>(o)->center)); } },
        { "yr::SphereCollider3D", "radius", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::SphereCollider3D*>(o)->radius)); } },
        { "yr::BoxCollider3D", "size", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::BoxCollider3D*>(o)->size)); } },
        { "yr::BoxCollider3D", "center", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::BoxCollider3D*>(o)->center)); } },
        { "yr::BoxCollider3D", "rotation", "quat", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::BoxCollider3D*>(o)->rotation)); } },
        { "yr::CapsuleCollider3D", "center", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CapsuleCollider3D*>(o)->center)); } },
        { "yr::CapsuleCollider3D", "rotation", "quat", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CapsuleCollider3D*>(o)->rotation)); } },
        { "yr::CapsuleCollider3D", "halfHeight", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CapsuleCollider3D*>(o)->halfHeight)); } },
        { "yr::CapsuleCollider3D", "radius", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CapsuleCollider3D*>(o)->radius)); } },
        { "yr::CylinderCollider3D", "center", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CylinderCollider3D*>(o)->center)); } },
        { "yr::CylinderCollider3D", "rotation", "quat", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CylinderCollider3D*>(o)->rotation)); } },
        { "yr::CylinderCollider3D", "halfHeight", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CylinderCollider3D*>(o)->halfHeight)); } },
        { "yr::CylinderCollider3D", "radius", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CylinderCollider3D*>(o)->radius)); } },
        { "yr::MeshCollider3D", "mesh", "AssetRef<MeshAsset>", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshCollider3D*>(o)->mesh)); } },
        { "yr::MeshCollider3D", "lod", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshCollider3D*>(o)->lod)); } },
        { "yr::MeshCollider3D", "part", "int32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshCollider3D*>(o)->part)); } },
        { "yr::MeshCollider3D", "convex", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::MeshCollider3D*>(o)->convex)); } },
        { "yr::HeightFieldCollider3D", "scale", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::HeightFieldCollider3D*>(o)->scale)); } },
        { "yr::HeightFieldCollider3D", "offset", "vec3", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::HeightFieldCollider3D*>(o)->offset)); } },
        { "yr::HeightFieldCollider3D", "holeBelow", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::HeightFieldCollider3D*>(o)->holeBelow)); } },
        { "yr::CharacterController3D", "radius", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CharacterController3D*>(o)->radius)); } },
        { "yr::CharacterController3D", "halfHeight", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CharacterController3D*>(o)->halfHeight)); } },
        { "yr::CharacterController3D", "maxSlope", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CharacterController3D*>(o)->maxSlope)); } },
        { "yr::CharacterController3D", "stepHeight", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CharacterController3D*>(o)->stepHeight)); } },
        { "yr::CharacterController3D", "stickDown", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CharacterController3D*>(o)->stickDown)); } },
        { "yr::CharacterController3D", "mass", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CharacterController3D*>(o)->mass)); } },
        { "yr::CharacterController3D", "maxStrength", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CharacterController3D*>(o)->maxStrength)); } },
        { "yr::CharacterController3D", "gravityScale", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CharacterController3D*>(o)->gravityScale)); } },
        { "yr::CharacterController3D", "category", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CharacterController3D*>(o)->category)); } },
        { "yr::CharacterController3D", "mask", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CharacterController3D*>(o)->mask)); } },
        { "yr::CharacterController3D", "contactEvents", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CharacterController3D*>(o)->contactEvents)); } },
        { "yr::CharacterController3D", "sensorEvents", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CharacterController3D*>(o)->sensorEvents)); } },
    };
    const ::yr::ScriptApiFunction FUNCTIONS[] = {
        { "yr::PhysicsQueryShape3D", "sphere", "PhysicsQueryShape3D (const vec3 &, float)", ::yr::YRSA_0, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::PhysicsQueryShape3D", "box", "PhysicsQueryShape3D (const vec3 &, const vec3 &, const quat &)", ::yr::YRSA_1, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::PhysicsQueryShape3D", "capsule", "PhysicsQueryShape3D (const vec3 &, float, float, const quat &)", ::yr::YRSA_2, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
        { "yr::RigidBody3D", "handle", "uint32_t () const noexcept", ::yr::YRSA_3, uint8_t(0 | 0) },
        { "yr::CharacterController3D", "setWalk", "void (const vec3 &) noexcept", ::yr::YRSA_4, uint8_t(0 | 0) },
        { "yr::CharacterController3D", "jump", "void (float) noexcept", ::yr::YRSA_5, uint8_t(0 | 0) },
        { "yr::CharacterController3D", "groundState", "CharacterGround3D () const noexcept", ::yr::YRSA_6, uint8_t(0 | 0) },
        { "yr::CharacterController3D", "onGround", "bool () const noexcept", ::yr::YRSA_7, uint8_t(0 | 0) },
        { "yr::CharacterController3D", "groundNormal", "vec3 () const noexcept", ::yr::YRSA_8, uint8_t(0 | 0) },
        { "yr::CharacterController3D", "groundVelocity", "vec3 () const noexcept", ::yr::YRSA_9, uint8_t(0 | 0) },
        { "yr::CharacterController3D", "velocity", "vec3 () const noexcept", ::yr::YRSA_10, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "setGravity", "void (const vec3 &)", ::yr::YRSA_11, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "gravity", "vec3 () const noexcept", ::yr::YRSA_12, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "setStepPeriod", "bool (Duration)", ::yr::YRSA_13, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "stepPeriod", "Duration () const noexcept", ::yr::YRSA_14, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "setCollisionSteps", "bool (int)", ::yr::YRSA_15, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "collisionSteps", "int () const noexcept", ::yr::YRSA_16, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "setHitEventThreshold", "bool (float)", ::yr::YRSA_17, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "setRunning", "void (bool) noexcept", ::yr::YRSA_18, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "running", "bool () const noexcept", ::yr::YRSA_19, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "step", "void ()", ::yr::YRSA_20, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "flush", "void ()", ::yr::YRSA_21, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "clearTickEvents", "void () noexcept", ::yr::YRSA_22, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "passThrough", "bool (const Entity &, const Entity &)", ::yr::YRSA_23, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "debugDrawFlags", "uint32_t () const noexcept", ::yr::YRSA_24, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "debugDrawNow", "void ()", ::yr::YRSA_25, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "setDebugDrawCamera", "void (const vec3 &) noexcept", ::yr::YRSA_26, uint8_t(0 | 0) },
        { "yr::PhysicsWorld3D", "objectLayer", "uint32_t (uint32_t, uint32_t, bool)", ::yr::YRSA_27, uint8_t(0 | 0) },
    };
    }

    extern const ScriptApiModule YRS_API_physics3d;
    const ScriptApiModule YRS_API_physics3d = { "physics3d", TYPES, 20, FIELDS, 76, FUNCTIONS, 28 };
}
