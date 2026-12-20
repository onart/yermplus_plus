#ifndef YR_PHYSICS_WORLD2D_BOX2D_H_
#define YR_PHYSICS_WORLD2D_BOX2D_H_

// 2D 물리의 Box2D 직접 길(spec-52 PH 축 2 (나)). 일상은 yr_physics_world2d.h 의 우리 꼴로, 고급(모터·이음 세부·캐릭터 이동기 등)은
// 이 헤더를 넣고 부품·맥락에서 꺼낸 b2WorldId·b2BodyId·b2ShapeId 로 Box2D API 를 직접 부릅니다. 단위는 우리 꼴과 같은 픽셀입니다.
// 일반 헤더는 이 헤더를 넣지 않으므로 Box2D 는 이것을 넣은 소스에만 보입니다.
//
//   b2BodyId body = yr::bodyIdOf(rigidBody);          // 아직 만들지 않았으면 b2_nullBodyId(다음 스텝 앞이나 world.flush() 뒤에 생김)
//   b2Body_ApplyLinearImpulseToCenter(body, { 0, -300 }, true);
//   b2WorldId world = yr::worldIdOf(physics);
//
// 우리 층이 만든 몸·모양의 userData 는 우리 레코드입니다 — 바꾸지 마십시오(이벤트·질의가 노드를 찾는 데 씀).
// 우리 층이 만든 것을 b2DestroyBody·b2DestroyShape 로 직접 지우지 마십시오(부품을 떼면 지워짐).

#include "yr_physics_world2d.h"

#include <box2d/box2d.h>

#include <cstring>

namespace yr {

    static_assert(sizeof(b2WorldId) == sizeof(uint32_t), "b2WorldId 꼴이 바뀜");
    static_assert(sizeof(b2BodyId) == sizeof(uint64_t) && sizeof(b2ShapeId) == sizeof(uint64_t) && sizeof(b2ChainId) == sizeof(uint64_t),
                  "b2BodyId·b2ShapeId·b2ChainId 꼴이 바뀜");

    inline b2WorldId worldIdOf(uint32_t raw) noexcept { b2WorldId id; std::memcpy(&id, &raw, sizeof id); return id; }
    inline b2BodyId bodyIdOf(uint64_t raw) noexcept { b2BodyId id; std::memcpy(&id, &raw, sizeof id); return id; }
    inline b2ShapeId shapeIdOf(uint64_t raw) noexcept { b2ShapeId id; std::memcpy(&id, &raw, sizeof id); return id; }
    inline b2ChainId chainIdOf(uint64_t raw) noexcept { b2ChainId id; std::memcpy(&id, &raw, sizeof id); return id; }
    inline uint32_t rawOf(b2WorldId id) noexcept { uint32_t r; std::memcpy(&r, &id, sizeof r); return r; }
    inline uint64_t rawOf(b2BodyId id) noexcept { uint64_t r; std::memcpy(&r, &id, sizeof r); return r; }
    inline uint64_t rawOf(b2ShapeId id) noexcept { uint64_t r; std::memcpy(&r, &id, sizeof r); return r; }
    inline uint64_t rawOf(b2ChainId id) noexcept { uint64_t r; std::memcpy(&r, &id, sizeof r); return r; }

    /// 맥락의 월드.
    inline b2WorldId worldIdOf(const PhysicsWorld2D& world) noexcept { return worldIdOf(world.handle()); }
    /// 몸 부품의 몸(아직 없으면 b2_nullBodyId — 모든 칸 0).
    inline b2BodyId bodyIdOf(const RigidBody2D& body) noexcept { return bodyIdOf(body.handle()); }
    /// 모양 부품의 모양(ChainCollider2D 는 chainIdOf 로).
    inline b2ShapeId shapeIdOf(const Collider2DBase& collider) noexcept { return shapeIdOf(collider.handle()); }
    inline b2ChainId chainIdOf(const ChainCollider2D& chain) noexcept { return chainIdOf(chain.handle()); }
    /// 질의 결과의 모양.
    inline b2ShapeId shapeIdOf(const PhysicsHit2D& hit) noexcept { return shapeIdOf(hit.shape); }

}

#endif
