#version 450
// 빌트인 조명 패스 조각 셰이더(LitOutput::TONEMAPPED, *_SRGB 누적): 톤 매핑만.
#define YR_LIT_TONEMAP
#include "deferred_lighting_main.glsl"
