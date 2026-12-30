#version 450
#extension GL_EXT_samplerless_texture_functions : require
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 그리기로 도는 시뮬, 뿌리에서 묶인 마디까지, 도는 머리의 제한이 모자(KEEP_IN)뿐일 때. 본문은 hair_draw_sim.glsl.
#define HAIR_TAIL 0
#define HAIR_LIMITS 1
#define HAIR_JUDGE 0
#include "hair_draw_sim.glsl"
