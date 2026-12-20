// 생성 파일(tools/yr_scripting --api, spec-51 JR4) — 고치지 말고 다시 생성하십시오(안내는 tools/yr_scripting/yr_scripting_api.h).
// 엔진 모듈 physics2d: 해석 단위가 부를 수 있는 타입·칸·함수와 연결 함수.
#include "../yr_script_api.h"
#include "../../core/yr_type_id.h"
#include "../../physics/yr_physics_world2d.h"

namespace yr {
    constexpr ::yr::ScriptThunk YRSA_0 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::TileMapCollider2D::*)() const>(&::yr::TileMapCollider2D::shapeCount)>::get();
    constexpr ::yr::ScriptThunk YRSA_1 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld2D::*)(const ::yr::vec2 &)>(&::yr::PhysicsWorld2D::setGravity)>::get();
    constexpr ::yr::ScriptThunk YRSA_2 = ::yr::scriptapi::Thunk<static_cast<::yr::vec2 (::yr::PhysicsWorld2D::*)() const>(&::yr::PhysicsWorld2D::gravity)>::get();
    constexpr ::yr::ScriptThunk YRSA_3 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::PhysicsWorld2D::*)(::yr::Duration)>(&::yr::PhysicsWorld2D::setStepPeriod)>::get();
    constexpr ::yr::ScriptThunk YRSA_4 = ::yr::scriptapi::Thunk<static_cast<::yr::Duration (::yr::PhysicsWorld2D::*)() const>(&::yr::PhysicsWorld2D::stepPeriod)>::get();
    constexpr ::yr::ScriptThunk YRSA_5 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::PhysicsWorld2D::*)(int)>(&::yr::PhysicsWorld2D::setSubsteps)>::get();
    constexpr ::yr::ScriptThunk YRSA_6 = ::yr::scriptapi::Thunk<static_cast<int (::yr::PhysicsWorld2D::*)() const>(&::yr::PhysicsWorld2D::substeps)>::get();
    constexpr ::yr::ScriptThunk YRSA_7 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::PhysicsWorld2D::*)(float)>(&::yr::PhysicsWorld2D::setHitEventThreshold)>::get();
    constexpr ::yr::ScriptThunk YRSA_8 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld2D::*)(bool)>(&::yr::PhysicsWorld2D::setRunning)>::get();
    constexpr ::yr::ScriptThunk YRSA_9 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::PhysicsWorld2D::*)() const>(&::yr::PhysicsWorld2D::running)>::get();
    constexpr ::yr::ScriptThunk YRSA_10 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld2D::*)()>(&::yr::PhysicsWorld2D::step)>::get();
    constexpr ::yr::ScriptThunk YRSA_11 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld2D::*)()>(&::yr::PhysicsWorld2D::flush)>::get();
    constexpr ::yr::ScriptThunk YRSA_12 = ::yr::scriptapi::Thunk<static_cast<bool (::yr::PhysicsWorld2D::*)(const ::yr::Entity &, const ::yr::Entity &)>(&::yr::PhysicsWorld2D::passThrough)>::get();
    constexpr ::yr::ScriptThunk YRSA_13 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld2D::*)()>(&::yr::PhysicsWorld2D::clearTickEvents)>::get();
    constexpr ::yr::ScriptThunk YRSA_14 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::PhysicsWorld2D::*)() const>(&::yr::PhysicsWorld2D::debugDrawFlags)>::get();
    constexpr ::yr::ScriptThunk YRSA_15 = ::yr::scriptapi::Thunk<static_cast<void (::yr::PhysicsWorld2D::*)()>(&::yr::PhysicsWorld2D::debugDrawNow)>::get();
    constexpr ::yr::ScriptThunk YRSA_16 = ::yr::scriptapi::Thunk<static_cast<uint32_t (::yr::PhysicsWorld2D::*)() const>(&::yr::PhysicsWorld2D::handle)>::get();
    constexpr ::yr::ScriptThunk YRSA_17 = ::yr::scriptapi::Thunk<static_cast<bool (*)(float)>(&::yr::PhysicsWorld2D::setPixelsPerMeter)>::get();
    constexpr ::yr::ScriptThunk YRSA_18 = ::yr::scriptapi::Thunk<static_cast<float (*)()>(&::yr::PhysicsWorld2D::pixelsPerMeter)>::get();
}

namespace yr {
    namespace {
    const ::yr::ScriptApiType TYPES[] = {
        { "yr::PhysicsWorld2D", "class", "", sizeof(::yr::PhysicsWorld2D), alignof(::yr::PhysicsWorld2D), ::yr::scriptapi::TypeOf<::yr::PhysicsWorld2D>::ops(), &::yr::typeId<::yr::PhysicsWorld2D>, ::yr::scriptapi::TypeOf<::yr::PhysicsWorld2D>::flags(false) },
        { "yr::RigidBody2DType", "enum", "", sizeof(::yr::RigidBody2DType), alignof(::yr::RigidBody2DType), ::yr::scriptapi::TypeOf<::yr::RigidBody2DType>::ops(), &::yr::typeId<::yr::RigidBody2DType>, ::yr::scriptapi::TypeOf<::yr::RigidBody2DType>::flags(false) },
        { "yr::Collider2DKind", "enum", "", sizeof(::yr::Collider2DKind), alignof(::yr::Collider2DKind), ::yr::scriptapi::TypeOf<::yr::Collider2DKind>::ops(), &::yr::typeId<::yr::Collider2DKind>, ::yr::scriptapi::TypeOf<::yr::Collider2DKind>::flags(false) },
        { "yr::TileCollision2DShape", "enum", "", sizeof(::yr::TileCollision2DShape), alignof(::yr::TileCollision2DShape), ::yr::scriptapi::TypeOf<::yr::TileCollision2DShape>::ops(), &::yr::typeId<::yr::TileCollision2DShape>, ::yr::scriptapi::TypeOf<::yr::TileCollision2DShape>::flags(false) },
        { "yr::Collider2DMaterial", "struct", "", sizeof(::yr::Collider2DMaterial), alignof(::yr::Collider2DMaterial), ::yr::scriptapi::TypeOf<::yr::Collider2DMaterial>::ops(), &::yr::typeId<::yr::Collider2DMaterial>, ::yr::scriptapi::TypeOf<::yr::Collider2DMaterial>::flags(false) },
        { "yr::PhysicsEvent2DKind", "enum", "", sizeof(::yr::PhysicsEvent2DKind), alignof(::yr::PhysicsEvent2DKind), ::yr::scriptapi::TypeOf<::yr::PhysicsEvent2DKind>::ops(), &::yr::typeId<::yr::PhysicsEvent2DKind>, ::yr::scriptapi::TypeOf<::yr::PhysicsEvent2DKind>::flags(false) },
        { "yr::PhysicsEvent2D", "struct", "", sizeof(::yr::PhysicsEvent2D), alignof(::yr::PhysicsEvent2D), ::yr::scriptapi::TypeOf<::yr::PhysicsEvent2D>::ops(), &::yr::typeId<::yr::PhysicsEvent2D>, ::yr::scriptapi::TypeOf<::yr::PhysicsEvent2D>::flags(false) },
        { "yr::PhysicsQueryFilter2D", "struct", "", sizeof(::yr::PhysicsQueryFilter2D), alignof(::yr::PhysicsQueryFilter2D), ::yr::scriptapi::TypeOf<::yr::PhysicsQueryFilter2D>::ops(), &::yr::typeId<::yr::PhysicsQueryFilter2D>, ::yr::scriptapi::TypeOf<::yr::PhysicsQueryFilter2D>::flags(false) },
        { "yr::PhysicsHit2D", "struct", "", sizeof(::yr::PhysicsHit2D), alignof(::yr::PhysicsHit2D), ::yr::scriptapi::TypeOf<::yr::PhysicsHit2D>::ops(), &::yr::typeId<::yr::PhysicsHit2D>, ::yr::scriptapi::TypeOf<::yr::PhysicsHit2D>::flags(false) },
        { "yr::RigidBody2D", "struct", "", sizeof(::yr::RigidBody2D), alignof(::yr::RigidBody2D), ::yr::scriptapi::TypeOf<::yr::RigidBody2D>::ops(), &::yr::typeId<::yr::RigidBody2D>, ::yr::scriptapi::TypeOf<::yr::RigidBody2D>::flags(false) },
        { "yr::Collider2DBase", "struct", "", sizeof(::yr::Collider2DBase), alignof(::yr::Collider2DBase), ::yr::scriptapi::TypeOf<::yr::Collider2DBase>::ops(), &::yr::typeId<::yr::Collider2DBase>, ::yr::scriptapi::TypeOf<::yr::Collider2DBase>::flags(false) },
        { "yr::CircleCollider2D", "struct", "", sizeof(::yr::CircleCollider2D), alignof(::yr::CircleCollider2D), ::yr::scriptapi::TypeOf<::yr::CircleCollider2D>::ops(), &::yr::typeId<::yr::CircleCollider2D>, ::yr::scriptapi::TypeOf<::yr::CircleCollider2D>::flags(false) },
        { "yr::CapsuleCollider2D", "struct", "", sizeof(::yr::CapsuleCollider2D), alignof(::yr::CapsuleCollider2D), ::yr::scriptapi::TypeOf<::yr::CapsuleCollider2D>::ops(), &::yr::typeId<::yr::CapsuleCollider2D>, ::yr::scriptapi::TypeOf<::yr::CapsuleCollider2D>::flags(false) },
        { "yr::BoxCollider2D", "struct", "", sizeof(::yr::BoxCollider2D), alignof(::yr::BoxCollider2D), ::yr::scriptapi::TypeOf<::yr::BoxCollider2D>::ops(), &::yr::typeId<::yr::BoxCollider2D>, ::yr::scriptapi::TypeOf<::yr::BoxCollider2D>::flags(false) },
        { "yr::PolygonCollider2D", "struct", "", sizeof(::yr::PolygonCollider2D), alignof(::yr::PolygonCollider2D), ::yr::scriptapi::TypeOf<::yr::PolygonCollider2D>::ops(), &::yr::typeId<::yr::PolygonCollider2D>, ::yr::scriptapi::TypeOf<::yr::PolygonCollider2D>::flags(false) },
        { "yr::ChainCollider2D", "struct", "", sizeof(::yr::ChainCollider2D), alignof(::yr::ChainCollider2D), ::yr::scriptapi::TypeOf<::yr::ChainCollider2D>::ops(), &::yr::typeId<::yr::ChainCollider2D>, ::yr::scriptapi::TypeOf<::yr::ChainCollider2D>::flags(false) },
        { "yr::TileMapCollider2D", "struct", "", sizeof(::yr::TileMapCollider2D), alignof(::yr::TileMapCollider2D), ::yr::scriptapi::TypeOf<::yr::TileMapCollider2D>::ops(), &::yr::typeId<::yr::TileMapCollider2D>, ::yr::scriptapi::TypeOf<::yr::TileMapCollider2D>::flags(false) },
        { "yr::TileCollisionKind2D", "struct", "", sizeof(::yr::TileCollisionKind2D), alignof(::yr::TileCollisionKind2D), ::yr::scriptapi::TypeOf<::yr::TileCollisionKind2D>::ops(), &::yr::typeId<::yr::TileCollisionKind2D>, ::yr::scriptapi::TypeOf<::yr::TileCollisionKind2D>::flags(false) },
    };
    const ::yr::ScriptApiField FIELDS[] = {
        { "yr::Collider2DMaterial", "friction", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider2DMaterial*>(o)->friction)); } },
        { "yr::Collider2DMaterial", "restitution", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider2DMaterial*>(o)->restitution)); } },
        { "yr::Collider2DMaterial", "density", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider2DMaterial*>(o)->density)); } },
        { "yr::Collider2DMaterial", "sensor", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider2DMaterial*>(o)->sensor)); } },
        { "yr::Collider2DMaterial", "category", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider2DMaterial*>(o)->category)); } },
        { "yr::Collider2DMaterial", "mask", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider2DMaterial*>(o)->mask)); } },
        { "yr::Collider2DMaterial", "contactEvents", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider2DMaterial*>(o)->contactEvents)); } },
        { "yr::Collider2DMaterial", "hitEvents", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider2DMaterial*>(o)->hitEvents)); } },
        { "yr::Collider2DMaterial", "sensorEvents", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider2DMaterial*>(o)->sensorEvents)); } },
        { "yr::Collider2DMaterial", "oneWay", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider2DMaterial*>(o)->oneWay)); } },
        { "yr::Collider2DMaterial", "tangentSpeed", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider2DMaterial*>(o)->tangentSpeed)); } },
        { "yr::PhysicsEvent2D", "kind", "PhysicsEvent2DKind", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent2D*>(o)->kind)); } },
        { "yr::PhysicsEvent2D", "validA", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent2D*>(o)->validA)); } },
        { "yr::PhysicsEvent2D", "validB", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent2D*>(o)->validB)); } },
        { "yr::PhysicsEvent2D", "nodeA", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent2D*>(o)->nodeA)); } },
        { "yr::PhysicsEvent2D", "nodeB", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent2D*>(o)->nodeB)); } },
        { "yr::PhysicsEvent2D", "bodyA", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent2D*>(o)->bodyA)); } },
        { "yr::PhysicsEvent2D", "bodyB", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent2D*>(o)->bodyB)); } },
        { "yr::PhysicsEvent2D", "point", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent2D*>(o)->point)); } },
        { "yr::PhysicsEvent2D", "normal", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent2D*>(o)->normal)); } },
        { "yr::PhysicsEvent2D", "strength", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsEvent2D*>(o)->strength)); } },
        { "yr::PhysicsQueryFilter2D", "category", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsQueryFilter2D*>(o)->category)); } },
        { "yr::PhysicsQueryFilter2D", "mask", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsQueryFilter2D*>(o)->mask)); } },
        { "yr::PhysicsHit2D", "node", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsHit2D*>(o)->node)); } },
        { "yr::PhysicsHit2D", "body", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsHit2D*>(o)->body)); } },
        { "yr::PhysicsHit2D", "point", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsHit2D*>(o)->point)); } },
        { "yr::PhysicsHit2D", "normal", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsHit2D*>(o)->normal)); } },
        { "yr::PhysicsHit2D", "fraction", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PhysicsHit2D*>(o)->fraction)); } },
        { "yr::RigidBody2D", "type", "RigidBody2DType", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody2D*>(o)->type)); } },
        { "yr::RigidBody2D", "linearVelocity", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody2D*>(o)->linearVelocity)); } },
        { "yr::RigidBody2D", "angularVelocity", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody2D*>(o)->angularVelocity)); } },
        { "yr::RigidBody2D", "linearDamping", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody2D*>(o)->linearDamping)); } },
        { "yr::RigidBody2D", "angularDamping", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody2D*>(o)->angularDamping)); } },
        { "yr::RigidBody2D", "gravityScale", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody2D*>(o)->gravityScale)); } },
        { "yr::RigidBody2D", "fixedRotation", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody2D*>(o)->fixedRotation)); } },
        { "yr::RigidBody2D", "bullet", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody2D*>(o)->bullet)); } },
        { "yr::RigidBody2D", "allowSleep", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody2D*>(o)->allowSleep)); } },
        { "yr::RigidBody2D", "awake", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::RigidBody2D*>(o)->awake)); } },
        { "yr::Collider2DBase", "material", "Collider2DMaterial", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::Collider2DBase*>(o)->material)); } },
        { "yr::CircleCollider2D", "center", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CircleCollider2D*>(o)->center)); } },
        { "yr::CircleCollider2D", "radius", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CircleCollider2D*>(o)->radius)); } },
        { "yr::CapsuleCollider2D", "center1", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CapsuleCollider2D*>(o)->center1)); } },
        { "yr::CapsuleCollider2D", "center2", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CapsuleCollider2D*>(o)->center2)); } },
        { "yr::CapsuleCollider2D", "radius", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::CapsuleCollider2D*>(o)->radius)); } },
        { "yr::BoxCollider2D", "size", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::BoxCollider2D*>(o)->size)); } },
        { "yr::BoxCollider2D", "center", "vec2", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::BoxCollider2D*>(o)->center)); } },
        { "yr::BoxCollider2D", "angle", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::BoxCollider2D*>(o)->angle)); } },
        { "yr::BoxCollider2D", "radius", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::BoxCollider2D*>(o)->radius)); } },
        { "yr::PolygonCollider2D", "radius", "float", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::PolygonCollider2D*>(o)->radius)); } },
        { "yr::ChainCollider2D", "loop", "bool", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::ChainCollider2D*>(o)->loop)); } },
        { "yr::TileMapCollider2D", "layer", "String", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TileMapCollider2D*>(o)->layer)); } },
        { "yr::TileCollisionKind2D", "collider", "Entity", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TileCollisionKind2D*>(o)->collider)); } },
        { "yr::TileCollisionKind2D", "kind", "uint32_t", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TileCollisionKind2D*>(o)->kind)); } },
        { "yr::TileCollisionKind2D", "shape", "TileCollision2DShape", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TileCollisionKind2D*>(o)->shape)); } },
        { "yr::TileCollisionKind2D", "material", "Collider2DMaterial", +[](void* o) -> void* { return const_cast<void*>(static_cast<const void*>(&static_cast<::yr::TileCollisionKind2D*>(o)->material)); } },
    };
    const ::yr::ScriptApiFunction FUNCTIONS[] = {
        { "yr::TileMapCollider2D", "shapeCount", "uint32_t () const noexcept", ::yr::YRSA_0, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "setGravity", "void (const vec2 &)", ::yr::YRSA_1, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "gravity", "vec2 () const noexcept", ::yr::YRSA_2, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "setStepPeriod", "bool (Duration)", ::yr::YRSA_3, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "stepPeriod", "Duration () const noexcept", ::yr::YRSA_4, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "setSubsteps", "bool (int)", ::yr::YRSA_5, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "substeps", "int () const noexcept", ::yr::YRSA_6, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "setHitEventThreshold", "bool (float)", ::yr::YRSA_7, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "setRunning", "void (bool) noexcept", ::yr::YRSA_8, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "running", "bool () const noexcept", ::yr::YRSA_9, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "step", "void ()", ::yr::YRSA_10, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "flush", "void ()", ::yr::YRSA_11, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "passThrough", "bool (const Entity &, const Entity &)", ::yr::YRSA_12, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "clearTickEvents", "void () noexcept", ::yr::YRSA_13, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "debugDrawFlags", "uint32_t () const noexcept", ::yr::YRSA_14, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "debugDrawNow", "void ()", ::yr::YRSA_15, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "handle", "uint32_t () const noexcept", ::yr::YRSA_16, uint8_t(0 | 0) },
        { "yr::PhysicsWorld2D", "setPixelsPerMeter", "bool (float)", ::yr::YRSA_17, uint8_t(::yr::ScriptApiFunction::STATIC | ::yr::ScriptApiFunction::OUTSIDE) },
        { "yr::PhysicsWorld2D", "pixelsPerMeter", "float ()", ::yr::YRSA_18, uint8_t(::yr::ScriptApiFunction::STATIC | 0) },
    };
    }

    extern const ScriptApiModule YRS_API_physics2d;
    const ScriptApiModule YRS_API_physics2d = { "physics2d", TYPES, 18, FIELDS, 55, FUNCTIONS, 19 };
}
