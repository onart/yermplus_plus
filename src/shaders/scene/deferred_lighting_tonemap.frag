#version 450
// 빌트인 조명 패스 조각 셰이더(LitOutput::TONEMAPPED, UNORM 누적): 톤 매핑 + sRGB 인코딩.
#define YR_LIT_TONEMAP
#define YR_LIT_ENCODE
#include "deferred_lighting_main.glsl"
