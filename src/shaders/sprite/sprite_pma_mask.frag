#version 450
// 빌트인 스프라이트 조각 셰이더의 미리 곱한 알파 + 마스크 판(SpriteMode::PMA)(9-slice 도 씀).
#define YR_PMA
#define YR_MASK
#include "sprite_frag_main.glsl"
