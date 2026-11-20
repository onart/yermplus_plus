#version 450
// 빌트인 lit 조각 셰이더의 AO + SSR 판(LitScreenSpace::AMBIENT_OCCLUSION | REFLECTION, HDR·SHADOW_MAP, spec-09c RT4e): 세트 1 이 AO + SSR 판
// (light_layout.glsl 표, View3D::screenSpaceViewSet). 조각은 lit_main.glsl 머리.
#define YR_SCREEN_AO
#define YR_SCREEN_SSR
#include "lit_main.glsl"
