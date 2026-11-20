#version 450
// 빌트인 lit 정점 셰이더의 프로브 + SSR + 접촉 판(세트 1 배치가 조각 lit_probe_screen_ssr_contact.frag 와 같음). 본문은 lit_vertex.glsl.
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
#define YR_PROBE_GI
#define YR_SCREEN_SSR
#define YR_SCREEN_CONTACT
#include "lit_vertex.glsl"
