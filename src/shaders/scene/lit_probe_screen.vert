#version 450
// 빌트인 lit 정점 셰이더의 프로브 + AO 판(세트 1 프로브+AO 판 — 조각 lit_probe_screen.frag 와 같은 세트 배치). 본문은 lit_vertex.glsl.
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
#define YR_PROBE_GI
#define YR_SCREEN_AO
#include "lit_vertex.glsl"
