#version 450
#pragma yr_ray_query
// 빌트인 조명 패스 조각 셰이더의 forward+ 마스크 판(LitShadowMode::RAY_MASK, spec-09d RTD-b, 세트 1 forward+ 마스크 판). 조각은 deferred_lighting_main.glsl 머리.
#define YR_RAY_MASK
#define YR_LIGHT_CLUSTERS
#include "deferred_lighting_main.glsl"
