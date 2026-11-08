#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 빌트인 조명 패스 조각 셰이더의 forward+ 판(LitOutput::TONEMAPPED, *_SRGB 누적).
#define YR_LIGHT_CLUSTERS
#define YR_LIT_TONEMAP
#include "deferred_lighting_main.glsl"
