#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// deferred 화면 공간 합성의 프로브 SSR 판(ScreenSpaceComposite, spec-09c RT4e). 본문 deferred_screen_main.glsl.
#define YR_PROBE_GI
#define YR_COMPOSITE_NO_AO
#define YR_COMPOSITE_SSR
#include "deferred_screen_main.glsl"
