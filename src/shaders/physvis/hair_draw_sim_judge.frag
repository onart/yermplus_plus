#version 450
#extension GL_EXT_samplerless_texture_functions : require
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 그리기로 도는 시뮬, 뿌리에서 묶인 마디까지, 덮개의 뒤를 판정하는 프레임의 첫 패스(제한도 다 함). 본문은 hair_draw_sim.glsl.
#define HAIR_TAIL 0
#define HAIR_LIMITS 2
#define HAIR_JUDGE 1
#include "hair_draw_sim.glsl"
