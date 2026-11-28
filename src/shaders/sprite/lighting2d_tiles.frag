#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 2D 조명 패스 조각 셰이더의 타일 판(저장 버퍼 — 빛 + 16×16 타일 목록). 본문은 lighting2d_main.glsl.
#define YR_LIGHT2D_TILES
#include "lighting2d_main.glsl"
