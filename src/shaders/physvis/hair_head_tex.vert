#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 머리 바탕, 텍스처를 읽는 판. 본문은 hair_head_vert.glsl.
#define HAIR_TEXTURES 1
#include "hair_head_vert.glsl"
