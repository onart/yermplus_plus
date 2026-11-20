#version 450
// 빌트인 lit 정점 셰이더의 AO + SSR + 접촉 판(세트 1 배치가 조각 lit_screen_ao_ssr_contact.frag 와 같음). 본문은 lit_vertex.glsl.
#define YR_SCREEN_AO
#define YR_SCREEN_SSR
#define YR_SCREEN_CONTACT
#include "lit_vertex.glsl"
