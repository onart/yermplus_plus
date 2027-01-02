#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 다발 띠의 색(기본, 결 있음), 한 번에 다 그릴 때.
#define HAIR_SIDE 0
#define HAIR_CLUMP 1
#include "hair_strand_plain.glsl"
