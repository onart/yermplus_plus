#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 가닥 띠. 본문은 hair_strand_vert.glsl.
#define HAIR_TEXTURES 0
#define HAIR_PASS 0
#include "hair_strand_vert.glsl"
