#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 2D 조명 패스 조각 셰이더의 타일 판 + 그림자 비교 후보 최댓값 밉(spec-32 HLg, Shadow2DMode::MAX_MIP — 측정 후보). 본문은 lighting2d_main.glsl.
#define YR_LIGHT2D_TILES
#define YR_SHADOW_MAXMIP
#include "lighting2d_main.glsl"
