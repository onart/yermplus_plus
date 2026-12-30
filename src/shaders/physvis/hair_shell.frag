#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 굵힌 띠, 한 번에 다 그릴 때와 머리끈. 본문은 hair_shell.glsl.
#define HAIR_SIDE 0
#include "hair_shell.glsl"
