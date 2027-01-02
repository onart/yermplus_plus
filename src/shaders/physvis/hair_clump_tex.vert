#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 다발 띠. 텍스처를 읽는 판. 본문은 hair_clump_vert.glsl.
#define HAIR_TEXTURES 1
#define HAIR_PASS 0
#include "hair_clump_vert.glsl"
