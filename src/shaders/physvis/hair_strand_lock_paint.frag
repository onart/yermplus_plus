#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 덩어리의 색(그림체, 마른 끝 없이).
#define HAIR_SIDE 0
#define HAIR_LOCK 1
#define HAIR_CUT 0
#include "hair_strand_lock_paint.glsl"
