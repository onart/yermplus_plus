#version 450
// 빌트인 lit 깊이 선행 표면 + 모션 판(LitPipeline::depthSurfaceMotionPrepass, spec-09c RT4a): 색 0 RGBA16 표면, 색 1 RG16 모션. 본문 lit_depth_main.glsl.
#define YR_DEPTH_SURFACE
#define YR_DEPTH_MOTION
#include "lit_depth_main.glsl"
