#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 2D 조명 패스 조각 셰이더의 타일 판 + 그림자 주 경로 fragment 길(spec-32 HLd, 데스크톱 강제 — Horizon2DPath::FRAGMENT). 본문은 lighting2d_main.glsl.
#define YR_LIGHT2D_TILES
#define YR_SHADOW_HORIZON
#define YR_HORIZON_TEXTURE
#include "lighting2d_main.glsl"
