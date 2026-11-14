#version 450
// 빌트인 lit 깊이 선행 표면 판(LitPipeline::depthSurfacePrepass, spec-09c RT4a): 색 0 RGBA16_FLOAT(법선·거칠기·금속도). 본문 lit_depth_main.glsl.
#define YR_DEPTH_SURFACE
#include "lit_depth_main.glsl"
