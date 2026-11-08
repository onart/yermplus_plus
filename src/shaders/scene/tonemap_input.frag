#version 450
// 빌트인 톤 매핑 패스 조각 셰이더, 사슬 판(UNORM 첨부 1): 입력 첨부 0 을 톤 매핑해 sRGB 로 인코딩합니다.
#define YR_TONEMAP_INPUT
#define YR_TONEMAP_ENCODE
#include "tonemap_main.glsl"
