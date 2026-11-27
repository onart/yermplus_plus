#version 450
// 빌트인 톤 매핑 패스 조각 셰이더, 사슬 판(*_SRGB 첨부 1): 톤 매핑만 하고 인코딩은 하드웨어에 맡깁니다. 표본마다 도는 판(사슬 MSAA, spec-04q G9c — 입력 첨부 0 의 그 표본을 읽음).
#pragma yr_input_multisample
#define YR_TONEMAP_INPUT
#include "tonemap_main.glsl"
