#version 450
// 빌트인 톤 매핑 패스 조각 셰이더, 사슬 판(UNORM 첨부 1): 입력 첨부 0 을 톤 매핑해 sRGB 로 인코딩합니다. 표본마다 도는 판(사슬 MSAA, spec-04q G9c — 입력 첨부 0 의 그 표본을 읽음).
#pragma yr_input_multisample
#define YR_TONEMAP_INPUT
#define YR_TONEMAP_ENCODE
#include "tonemap_main.glsl"
