#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 굵힌 띠, 덮개의 뒤나 앞만 그릴 때. 본문은 hair_shell.glsl.
#define HAIR_SIDE 1
#include "hair_shell.glsl"
