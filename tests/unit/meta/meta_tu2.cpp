// test_meta.cpp 의 둘째 번역 단위: typeId 가 번역 단위를 넘어도 같은 값인지 보려고 따로 둡니다.

#include "yr_type_id.h"

struct Entity {};   // test_meta.cpp 와 같은 정의(ODR)
struct SharedTag;

size_t tu2TypeIdInt() { return yr::typeId<int>(); }
size_t tu2TypeIdSharedTag() { return yr::typeId<SharedTag>(); }
size_t tu2TypeIdEntity() { return yr::typeId<Entity>(); }
