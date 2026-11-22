// deferred 화면 공간 합성(ScreenSpaceComposite, yr_lit.h 머리말 "화면 공간 합성", spec-09c RT4d·RT4e)의 본문. 판마다 deferred_screen*.frag 가
// 넣습니다(YR_PROBE_GI — 프로브 가산 ProbeIndirectLighting 자리를 대신함, YR_COMPOSITE_NO_AO — 가림 없는 판, YR_COMPOSITE_SSR — 반사를 더하는 판).
// G 버퍼 사슬이 끝난 뒤의 보통 패스이고 텍스처(같은 크기)를 픽셀 그대로 읽어 새 타깃에 씁니다:
//   반구    누적 − (1 − 가림) × 반구 환경광 × 기본색(G 버퍼 쓰기가 누적에 넣은 환경광을 가림만큼 뺌)
//   프로브  누적 + (가림 × 프로브 확산 − 반구 환경광) × 기본색(deferred_probe.frag 식에 가림을 곱함)
//   가림 없는 판은 가림 = 1. 반사 판은 위에 F × (SSR rgb + (1 − a) × 대체 × 가림)을 더함 — F·대체는 lit_main.glsl YR_SCREEN_SSR 과 같은 식
//   (금속도는 G 버퍼 첨부 3 의 R, 보는 쪽은 yrViewDirection).
// 가림은 AmbientOcclusion::output()(R8, 0 = 다 가림), 반사는 ScreenSpaceReflection::output(). 깊이가 0(먼 면)이면 누적 그대로. 기본색은
// RGBA8 sRGB 라 G 버퍼 쓰기의 환경광과 1/255 안쪽 차가 남습니다(프로브 가산과 같음).
// 세트 0 = 텍스처(누적, 기본색, 법선·거칠기, 깊이[, 가림][, 재질(첨부 3), 반사]) + 점 샘플러, 세트 1 = 보통 판(반구) 또는 프로브 판(프로브).
#define YR_LIGHT_NO_INSTANCE
#include "light_layout.glsl"
#include "lit_types.glsl"
#include "gbuffer.glsl"
#ifdef YR_PROBE_GI
#include "probe_sample.glsl"
#endif

#ifdef YR_COMPOSITE_NO_AO
#define YR_COMPOSITE_AO_COUNT 0
#else
#define YR_COMPOSITE_AO_COUNT 1
#endif
#ifdef YR_COMPOSITE_SSR
#define YR_COMPOSITE_TEXTURES (6 + YR_COMPOSITE_AO_COUNT)
#else
#define YR_COMPOSITE_TEXTURES (4 + YR_COMPOSITE_AO_COUNT)
#endif

layout(set = 0, binding = 0) uniform texture2D screenTextures[YR_COMPOSITE_TEXTURES];   // 누적, 기본색, 법선·거칠기, 깊이[, 가림][, 재질, 반사]
#pragma yr_depth_load(0, 0)   // 원소 3 이 깊이 — 모두 texelFetch 만(WebGPU unfilterable-float, 색도 그 자리에 맞음)
layout(set = 0, binding = 1) uniform sampler screenSampler;

layout(push_constant) uniform Push {
    vec4 params;   // x 화면 회전, y = 1 이면 클립 z 가 -1~1
} push;

layout(location = 0) in vec2 inClip;
layout(location = 0) out vec4 outColor;

#if defined(YR_PROBE_GI) || defined(YR_COMPOSITE_SSR)
// 4×4 역행렬(deferred_lighting_main.glsl 과 같은 식).
mat4 yrScreenInverse(mat4 m) {
    float a00 = m[0][0], a01 = m[0][1], a02 = m[0][2], a03 = m[0][3];
    float a10 = m[1][0], a11 = m[1][1], a12 = m[1][2], a13 = m[1][3];
    float a20 = m[2][0], a21 = m[2][1], a22 = m[2][2], a23 = m[2][3];
    float a30 = m[3][0], a31 = m[3][1], a32 = m[3][2], a33 = m[3][3];
    float b00 = a00 * a11 - a01 * a10, b01 = a00 * a12 - a02 * a10, b02 = a00 * a13 - a03 * a10;
    float b03 = a01 * a12 - a02 * a11, b04 = a01 * a13 - a03 * a11, b05 = a02 * a13 - a03 * a12;
    float b06 = a20 * a31 - a21 * a30, b07 = a20 * a32 - a22 * a30, b08 = a20 * a33 - a23 * a30;
    float b09 = a21 * a32 - a22 * a31, b10 = a21 * a33 - a23 * a31, b11 = a22 * a33 - a23 * a32;
    float det = b00 * b11 - b01 * b10 + b02 * b09 + b03 * b08 - b04 * b07 + b05 * b06;
    return mat4(
        a11 * b11 - a12 * b10 + a13 * b09, a02 * b10 - a01 * b11 - a03 * b09, a31 * b05 - a32 * b04 + a33 * b03, a22 * b04 - a21 * b05 - a23 * b03,
        a12 * b08 - a10 * b11 - a13 * b07, a00 * b11 - a02 * b08 + a03 * b07, a32 * b02 - a30 * b05 - a33 * b01, a20 * b05 - a22 * b02 + a23 * b01,
        a10 * b10 - a11 * b08 + a13 * b06, a01 * b08 - a00 * b10 - a03 * b06, a30 * b04 - a31 * b02 + a33 * b00, a21 * b02 - a20 * b04 - a23 * b00,
        a11 * b07 - a10 * b09 - a12 * b06, a00 * b09 - a01 * b07 + a02 * b06, a31 * b01 - a30 * b03 - a32 * b00, a20 * b03 - a21 * b01 + a22 * b00) / det;
}

#endif

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 accum = texelFetch(sampler2D(screenTextures[0], screenSampler), p, 0);
    vec4 base = texelFetch(sampler2D(screenTextures[1], screenSampler), p, 0);
    vec4 normalRough = texelFetch(sampler2D(screenTextures[2], screenSampler), p, 0);
    float depth = texelFetch(sampler2D(screenTextures[3], screenSampler), p, 0).r;
#ifdef YR_COMPOSITE_NO_AO
    float occlusion = 1.0;
#else
    float occlusion = texelFetch(sampler2D(screenTextures[4], screenSampler), p, 0).r;
#endif
    if (depth <= 0.0) {   // 역 Z 의 먼 면: 그린 것이 없음 — 누적 그대로
        outColor = accum;
        return;
    }
    vec3 n = yrGBufferDecodeNormal(normalRough.rgb);
    vec3 hemisphere = mix(view.ambientGround.rgb, view.ambientSky.rgb, n.y * 0.5 + 0.5);
#if defined(YR_PROBE_GI) || defined(YR_COMPOSITE_SSR)
    float z = push.params.y > 0.5 ? depth * 2.0 - 1.0 : depth;
    vec4 w = yrScreenInverse(view.viewProj) * vec4(inClip, z, 1.0);
    vec3 world = w.xyz / w.w;
#endif
#ifdef YR_PROBE_GI
    vec3 probe = yrProbeIrradiance(gl_FragCoord.xy, world, n) / YR_PI;
    vec3 color = accum.rgb + (occlusion * probe - hemisphere) * base.rgb;
#else
    vec3 color = accum.rgb - (1.0 - occlusion) * hemisphere * base.rgb;
#endif
#ifdef YR_COMPOSITE_SSR
    {
        float metallic = yrGBufferDecodeMetallic(texelFetch(sampler2D(screenTextures[4 + YR_COMPOSITE_AO_COUNT], screenSampler), p, 0).r);
        vec4 reflection = texelFetch(sampler2D(screenTextures[5 + YR_COMPOSITE_AO_COUNT], screenSampler), p, 0);
        vec3 v = yrViewDirection(world);
        vec3 r = reflect(-v, n);
        float roughness = normalRough.a;
        float nv = max(dot(n, v), 0.0);
        vec3 f0 = mix(vec3(0.04), base.rgb, metallic);
        vec3 fresnel = f0 + (max(vec3(1.0 - roughness), f0) - f0) * pow(1.0 - nv, 5.0);
#ifdef YR_PROBE_GI
        vec3 fallback = yrProbeIrradiance(gl_FragCoord.xy, world, r) / YR_PI;
#else
        vec3 fallback = mix(view.ambientGround.rgb, view.ambientSky.rgb, r.y * 0.5 + 0.5);
#endif
        color += fresnel * (reflection.rgb + (1.0 - reflection.a) * fallback * occlusion);
    }
#endif
    outColor = vec4(color, accum.a);
}
