#version 450
// 빌트인 lit 조각 셰이더의 프로브 판(LitIndirectMode::PROBES, LitOutput::HDR, spec-09b Q7): 환경광 자리가 프로브 irradiance(lit_lighting.glsl
// yrLitAmbient)이고 세트 1 은 프로브 판(probe_layout.glsl, View3D::probeViewSet)입니다. 조각은 lit_main.glsl 머리.
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
#define YR_PROBE_GI
#include "lit_main.glsl"
