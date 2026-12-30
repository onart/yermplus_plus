#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 가닥 띠의 다발 번호(HairOutline::SCREEN, HairLines). 텍스처를 읽는 판. 본문은 hair_strand_vert.glsl.
#define HAIR_TEXTURES 1
#define HAIR_PASS 2
#include "hair_strand_vert.glsl"
