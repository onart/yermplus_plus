#version 450
#pragma yr_ray_query
// 빌트인 lit 정점 셰이더의 프로브 마스크 판(세트 1 프로브 마스크 판 — 조각 셰이더 lit_probe_raymask.frag 와 같은 세트 배치, 같은 판 표시,
// spec-09d RTD-b). 본문은 lit_vertex.glsl.
#define YR_PROBE_GI
#define YR_RAY_MASK
#include "lit_vertex.glsl"
