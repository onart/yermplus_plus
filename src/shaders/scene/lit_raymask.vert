#version 450
#pragma yr_ray_query
// 빌트인 lit 정점 셰이더의 광선 그림자 마스크 판(세트 1 마스크 판 — 조각 셰이더 lit_raymask.frag 와 같은 세트 배치, 같은 판 표시). 본문은
// lit_vertex.glsl 이라 깊이 선행(lit.vert)과 불투명의 EQUAL 비교가 맞습니다.
#define YR_RAY_MASK
#include "lit_vertex.glsl"
