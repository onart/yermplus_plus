#version 450
// 빌트인 lit 조각 셰이더의 AO 판(LitScreenSpace::AMBIENT_OCCLUSION, LitOutput::HDR·SHADOW_MAP·AMBIENT, spec-09c RT4d): 세트 1 이 AO 판
// (light_layout.glsl YR_SCREEN_AO, View3D::ambientOcclusionViewSet)이고 반구 환경광에 화면 공간 가림을 곱합니다. 조각은 lit_main.glsl 머리.
#define YR_SCREEN_AO
#include "lit_main.glsl"
