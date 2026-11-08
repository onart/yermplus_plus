#version 450
// 빌트인 톤 매핑 패스 조각 셰이더, 사슬 판(*_SRGB 첨부 1): 톤 매핑만 하고 인코딩은 하드웨어에 맡깁니다.
#define YR_TONEMAP_INPUT
#include "tonemap_main.glsl"
