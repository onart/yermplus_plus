// 가시성 함수의 기본 구현: 그림자 맵(spec-09a RT1, Q7). 조명 조각(lit_main.glsl·deferred_lighting_main.glsl)은 빛 하나의 그림자를
// yrVisibility 로 읽고, 셰이더 파일이 YR_VISIBILITY_CUSTOM 을 정하면 이 조각 대신 자기 구현(같은 시그니처)을 넣습니다.
// 넣기 전에 light_layout.glsl 이 있어야 합니다.
#ifndef YR_VISIBILITY_SHADOWMAP_GLSL_
#define YR_VISIBILITY_SHADOWMAP_GLSL_

// 빛 light 가 월드 점 world(법선 normal)에 닿는 비율(0~1). 그림자 아틀라스의 칸으로 읽습니다(light_layout.glsl 의 yrShadow).
float yrVisibility(YrLight light, vec3 world, vec3 normal) {
    return yrShadow(light, world, normal);
}

#endif
