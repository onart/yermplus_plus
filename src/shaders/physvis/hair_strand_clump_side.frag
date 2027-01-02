#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 다발 띠의 색(기본, 결 있음), 덮개의 뒤나 앞만 그릴 때(HairSide).
#define HAIR_SIDE 1
#define HAIR_CLUMP 1
#include "hair_strand_plain.glsl"
