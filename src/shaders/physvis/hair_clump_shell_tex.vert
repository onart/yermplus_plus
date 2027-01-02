#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 다발 띠를 선 굵기만큼 굵혀 뒤로 민 것(HairOutline::SHELL). 텍스처를 읽는 판. 본문은 hair_clump_vert.glsl.
#define HAIR_TEXTURES 1
#define HAIR_PASS 1
#include "hair_clump_vert.glsl"
