#version 450
// 빌트인 lit 조각 셰이더의 프로브 + AO + 접촉 판(LitScreenSpace::AMBIENT_OCCLUSION | CONTACT_SHADOW, HDR·SHADOW_MAP, spec-09c RT4f): 세트 1 이 프로브 + AO + 접촉 판
// (light_layout.glsl 표, View3D::screenSpaceViewSet). 조각은 lit_main.glsl 머리.
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
#define YR_PROBE_GI
#define YR_SCREEN_AO
#define YR_SCREEN_CONTACT
#include "lit_main.glsl"
