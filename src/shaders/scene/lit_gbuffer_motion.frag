#version 450
// 빌트인 lit G 버퍼 쓰기 모션 판(LitPipeline::gbufferMotion, spec-09c RT4a, HDR 만): 첨부 3 RGBA16_FLOAT 의 G·B 에 모션 벡터. 본문 lit_gbuffer_main.glsl.
#define YR_GBUFFER_MOTION
#include "lit_gbuffer_main.glsl"
