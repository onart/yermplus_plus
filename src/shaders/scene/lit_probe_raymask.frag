#version 450
#pragma yr_ray_query
// 빌트인 lit 조각 셰이더의 프로브 마스크 판(LitShadowMode::RAY_MASK + LitIndirectMode::PROBES, LitOutput::HDR, spec-09d RTD-b 축 4): 가시성은
// 광선 그림자 마스크(visibility_raymask.glsl), 환경광 자리는 프로브 irradiance 입니다. 세트 1 은 프로브 마스크 판(View3D::probeRayShadowMaskViewSet,
// light_layout.glsl 표). 광선은 쏘지 않고 RT 판 표시만. 조각은 lit_main.glsl 머리.
#define YR_PROBE_GI
#define YR_RAY_MASK
#define YR_VISIBILITY_CUSTOM
#include "lit_surface.glsl"
#include "visibility_raymask.glsl"
#include "lit_main.glsl"
