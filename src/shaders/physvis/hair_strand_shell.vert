#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 가닥 띠를 선 굵기만큼 굵혀 뒤로 민 것(HairOutline::SHELL). 본문은 hair_strand_vert.glsl.
#define HAIR_TEXTURES 0
#define HAIR_PASS 1
#include "hair_strand_vert.glsl"
