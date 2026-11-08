#version 460
#extension GL_EXT_ray_query : require
#pragma yr_ray_query
// 빌트인 lit 조각 셰이더의 ray query 판(LitOutput::HDR, LitShadowMode::RAY_QUERY — spec-09a Q7). 세트 1 은 광선 판이고, 방향광 그림자를
// TLAS 로 읽습니다(visibility_rayquery.glsl). 조각은 lit_main.glsl 머리. Vulkan·D3D12 만 굽습니다.
#define YR_RAY_QUERY
#define YR_VISIBILITY_CUSTOM
#include "lit_surface.glsl"
#include "visibility_rayquery.glsl"
#include "lit_main.glsl"
