#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// deferred 화면 공간 합성의 프로브 판(ScreenSpaceComposite, LitIndirectMode::PROBES — ProbeIndirectLighting 자리를 대신함). 본문
// deferred_screen_main.glsl.
#define YR_PROBE_GI
#include "deferred_screen_main.glsl"
