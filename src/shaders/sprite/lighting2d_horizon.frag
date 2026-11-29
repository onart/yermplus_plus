#version 450
// 2D 조명 패스 조각 셰이더의 GLES3·WebGL2 판(빛 UBO) + 그림자 주 경로 fragment 길(spec-32 HLd, 텍스처 아틀라스). 본문은 lighting2d_main.glsl.
#define YR_SHADOW_HORIZON
#define YR_HORIZON_TEXTURE
#include "lighting2d_main.glsl"
