#version 450
// 빌트인 lit G 버퍼 쓰기 조각 셰이더(LitOutput::TONEMAPPED): 누적 첨부 0 은 쓰지 않고 방출을 첨부 3 에 담습니다.
#define YR_LIT_TONEMAP
#include "lit_gbuffer_main.glsl"
