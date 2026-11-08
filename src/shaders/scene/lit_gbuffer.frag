#version 450
// 빌트인 lit G 버퍼 쓰기 조각 셰이더(LitOutput::HDR): 누적 첨부 0 에 환경광 + 방출, 첨부 1~3 에 표면. 조각은 lit_gbuffer_main.glsl 머리.
#include "lit_gbuffer_main.glsl"
