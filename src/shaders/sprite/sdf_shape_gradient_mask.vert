#version 450
// 빌트인 SDF 도형 정점 셰이더의 그라디언트 + 마스크 판(spec-31 OS3c).
#define YR_GRADIENT
#define YR_MASK
#include "sdf_shape_vert_main.glsl"
