#version 450
// 빌트인 lit 정점 셰이더의 프로브 + AO + SSR + 접촉 판(세트 1 배치가 조각 lit_probe_screen_ao_ssr_contact.frag 와 같음). 본문은 lit_vertex.glsl.
// 세트 1 텍스처 17 — GL·WebGPU 의 세트·단계당 16 을 넘어 그 둘에는 굽지 않음(사용자 2026-11-20, LitPipeline::create 가 모듈 생성 실패로 false).
#pragma yr_backends(vulkan, d3d11, d3d12)
#define YR_PROBE_GI
#define YR_SCREEN_AO
#define YR_SCREEN_SSR
#define YR_SCREEN_CONTACT
#include "lit_vertex.glsl"
