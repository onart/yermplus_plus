#version 460
#extension GL_EXT_ray_query : require
#pragma yr_ray_query
// 빌트인 lit 정점 셰이더의 ray query 판(세트 1 광선 판 — 조각 셰이더 lit_rayquery.frag 와 같은 세트 배치). 본문은 lit_vertex.glsl 이라
// 깊이 선행(lit.vert)과 불투명의 EQUAL 비교가 맞습니다. Vulkan·D3D12 만 굽습니다.
#define YR_RAY_QUERY
#include "lit_vertex.glsl"
