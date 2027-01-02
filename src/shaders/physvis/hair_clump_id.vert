#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 다발 띠의 다발 번호(HairOutline::SCREEN, HairLines). 본문은 hair_clump_vert.glsl.
#define HAIR_TEXTURES 0
#define HAIR_PASS 2
#include "hair_clump_vert.glsl"
