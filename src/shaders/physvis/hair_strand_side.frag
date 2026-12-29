#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 가닥 띠의 색, 덮개의 뒤나 앞만 그릴 때(HairSide). discard 가 있기만 해도 폰의 깊이 거르기가 꺼지므로 따로 둠. 본문은 hair_strand_color.glsl.
#define HAIR_SIDE 1
#include "hair_strand_color.glsl"
