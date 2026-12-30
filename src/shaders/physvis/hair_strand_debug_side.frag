#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 가닥의 색(들여다보기), 덮개의 뒤나 앞만 그릴 때(HairSide).
#define HAIR_SIDE 1
#include "hair_strand_debug.glsl"
