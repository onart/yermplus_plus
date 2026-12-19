#ifndef YR_PHYSICS_WORLD2D_BOX2D_H_
#define YR_PHYSICS_WORLD2D_BOX2D_H_

// 2D 물리의 Box2D 직접 길(spec-52 PH 축 2 (나)). 일상은 yr_physics_world2d.h 의 우리 꼴로, 고급(모터·이음 세부·캐릭터 이동기 등)은
// 이 헤더를 넣고 부품·맥락에서 꺼낸 b2WorldId·b2BodyId·b2ShapeId 로 Box2D API 를 직접 부릅니다. 단위는 우리 꼴과 같은 픽셀입니다.
// 일반 헤더는 이 헤더를 넣지 않으므로 Box2D 는 이것을 넣은 소스에만 보입니다.

#include "yr_physics_world2d.h"

#include <box2d/box2d.h>

#endif
