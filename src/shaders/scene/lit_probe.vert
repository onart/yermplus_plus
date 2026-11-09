#version 450
// 빌트인 lit 정점 셰이더의 프로브 판(세트 1 프로브 판 — 조각 lit_probe.frag 와 같은 세트 배치). 본문은 lit_vertex.glsl 이라 깊이 선행과
// 불투명의 EQUAL 비교가 맞습니다.
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
#define YR_PROBE_GI
#include "lit_vertex.glsl"
