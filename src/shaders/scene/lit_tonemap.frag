#version 450
// 빌트인 lit 조각 셰이더(LitOutput::TONEMAPPED, UNORM 타깃): 보기의 노출·곡선으로 톤 매핑하고 sRGB 로 인코딩합니다.
#define YR_LIT_TONEMAP
#define YR_LIT_ENCODE
#include "lit_shading.glsl"
