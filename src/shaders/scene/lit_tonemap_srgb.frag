#version 450
// 빌트인 lit 조각 셰이더(LitOutput::TONEMAPPED, sRGB 타깃): 톤 매핑만 하고 인코딩은 하드웨어에 맡깁니다(Material::setSrgbFragmentShader).
#define YR_LIT_TONEMAP
#include "lit_shading.glsl"
