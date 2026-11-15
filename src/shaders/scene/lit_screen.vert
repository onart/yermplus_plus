#version 450
// 빌트인 lit 정점 셰이더의 AO 판(세트 1 AO 판 — 조각 lit_screen.frag 와 같은 세트 배치). 본문은 lit_vertex.glsl 이라 깊이 선행과
// 불투명의 EQUAL 비교가 맞습니다.
#define YR_SCREEN_AO
#include "lit_vertex.glsl"
