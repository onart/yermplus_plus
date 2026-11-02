#version 450
// 빌트인 톤 매핑 패스 조각 셰이더(UNORM 타깃): 톤 매핑 후 sRGB 로 인코딩합니다.
#define YR_TONEMAP_ENCODE
#include "tonemap_body.glsl"
