#version 450
#pragma yr_ray_query
// 빌트인 조명 패스 조각 셰이더의 마스크 판(LitShadowMode::RAY_MASK, LitOutput::HDR, spec-09d RTD-b): 사슬을 나눈 뒤의 보통 패스로 G 버퍼
// 텍스처를 읽고 빛마다의 가시성을 광선 그림자 마스크에서 읽습니다(세트 1 마스크 판). 광선은 쏘지 않고 RT 판 표시만. 조각은 deferred_lighting_main.glsl 머리.
#define YR_RAY_MASK
#include "deferred_lighting_main.glsl"
