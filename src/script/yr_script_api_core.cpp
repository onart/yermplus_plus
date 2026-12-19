// 엔진 API 의 core 모듈(spec-51 JR4) — 모듈 표(yr_modules.json) 헤더 밖에 있는 엔진 바탕. 손으로 씀(생성기는 목록에 이름만 넣음).
// Entity: 값(참조 세는 핸들)·살았나·죽이기·같은가·핸들 놓기. 부품 찾기(getComponent<T>)는 VM 의 PGET·PHAS 와 ScriptApi::findPart.
#include "yr_script_api.h"
#include "../core/yr_generic_update.h"
#include "../core/yr_type_id.h"

#include <new>

namespace yr {
    namespace {
        bool entitySame(const Entity& a, const Entity& b) { return a == b; }

        /// Yrs 의 Entity 기본값은 빈 핸들(굽기 쪽 생성 코드도 `Entity x{ nullptr }`) — C++ 기본 생성자(새 엔티티를 만듦)가 아님.
        ScriptTypeOps entityOps() {
            ScriptTypeOps o = *scriptapi::TypeOf<Entity>::ops();
            o.construct = +[](void*, void* at) { ::new (at) Entity(nullptr); };
            return o;
        }
        const ScriptTypeOps ENTITY_OPS = entityOps();

        const ScriptApiType TYPES[] = {
            { "yr::Entity", "class", "", sizeof(Entity), alignof(Entity), &ENTITY_OPS, &typeId<Entity>,
              scriptapi::TypeOf<Entity>::flags(false) },
        };
        const ScriptApiFunction FUNCTIONS[] = {
            { "yr::Entity", "isAlive", "bool () const noexcept", scriptapi::Thunk<static_cast<bool (Entity::*)() const>(&Entity::isAlive)>::get(), 0 },
            { "yr::Entity", "destroy", "void ()", scriptapi::Thunk<static_cast<void (Entity::*)()>(&Entity::destroy)>::get(), 0 },
            { "yr::Entity", "reset", "void () noexcept", scriptapi::Thunk<static_cast<void (Entity::*)()>(&Entity::reset)>::get(), 0 },
            { "", "yr::entitySame", "bool (const Entity &, const Entity &)", scriptapi::Thunk<&entitySame>::get(), 0 },
        };
    }

    extern const ScriptApiModule YRS_API_core;
    const ScriptApiModule YRS_API_core = { "core", TYPES, 1, nullptr, 0, FUNCTIONS, 4 };
}
