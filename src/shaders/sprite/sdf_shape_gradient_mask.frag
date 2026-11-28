#version 450
// 빌트인 SDF 도형 조각 셰이더의 그라디언트 + 마스크 판(spec-31 OS3c).
#define YR_GRADIENT
#define YR_MASK
#include "sdf_shape_frag_main.glsl"
