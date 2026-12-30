#version 450
#extension GL_EXT_samplerless_texture_functions : require
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 그리기로 펴는 가닥 점, 움직임 제한이 있는 머리가 하나라도 있을 때. 본문은 hair_draw_strand.glsl.
#define HAIR_LIMITS 1
#define HAIR_COVERS 0
#include "hair_draw_strand.glsl"
