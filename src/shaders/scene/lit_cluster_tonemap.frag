#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 빌트인 lit 조각 셰이더의 forward+ 판(LitOutput::TONEMAPPED, UNORM 타깃).
#define YR_LIGHT_CLUSTERS
#define YR_LIT_TONEMAP
#define YR_LIT_ENCODE
#include "lit_main.glsl"
