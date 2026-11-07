#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 빌트인 lit 조각 셰이더의 forward+ 판(LitOutput::HDR). 조각은 lit_main.glsl 머리.
#define YR_LIGHT_CLUSTERS
#include "lit_main.glsl"
