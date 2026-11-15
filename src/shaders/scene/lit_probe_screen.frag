#version 450
// 빌트인 lit 조각 셰이더의 프로브 + AO 판(LitIndirectMode::PROBES + LitScreenSpace::AMBIENT_OCCLUSION, HDR·SHADOW_MAP, spec-09c RT4d):
// 세트 1 이 프로브+AO 판(light_layout.glsl 표, View3D::probeAmbientOcclusionViewSet)이고 프로브 irradiance 에 화면 공간 가림을 곱합니다.
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
#define YR_PROBE_GI
#define YR_SCREEN_AO
#include "lit_main.glsl"
