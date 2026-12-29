#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 가닥 띠의 색, 한 번에 다 그릴 때. 본문은 hair_strand_color.glsl.
#define HAIR_SIDE 0
#include "hair_strand_color.glsl"
