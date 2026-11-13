#version 450
#pragma yr_ray_query
// 빌트인 lit 조각 셰이더의 광선 그림자 마스크 판(LitOutput::HDR, LitShadowMode::RAY_MASK — spec-09d RTD-a). 세트 1 은 마스크 판이고 빛마다의
// 가시성을 마스크에서 읽습니다(visibility_raymask.glsl). 광선은 쏘지 않지만 RT 판이라 #pragma yr_ray_query 로 표시해 Vulkan·D3D12 의 ray query
// 장치에만 굽고 만듭니다(그 밖에서는 모듈 생성이 UNSUPPORTED — LitShadowMode::RAY_QUERY 와 같은 실패 길). 조각은 lit_main.glsl 머리.
#define YR_RAY_MASK
#define YR_VISIBILITY_CUSTOM
#include "lit_surface.glsl"
#include "visibility_raymask.glsl"
#include "lit_main.glsl"
