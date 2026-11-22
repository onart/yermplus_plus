#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// deferred 프로브 가산 패스(ProbeIndirectLighting, yr_lit.h 머리말 "프로브 가산", spec-09b Q7): G 버퍼 사슬이 끝난 뒤의 보통 패스입니다.
// 사슬이 남긴 텍스처(누적·기본색·법선·깊이, 같은 크기)를 픽셀 그대로 읽어 표면을 복원하고, 새 타깃에
// 누적 + (프로브 확산 − G 버퍼 쓰기가 넣은 반구 환경광) × 기본색 을 씁니다 — 결과는 환경광 자리가 프로브 irradiance 로 바뀐 것(forward 프로브 판과
// 같은 식, lit_lighting.glsl). 기본색은 RGBA8 sRGB 라 G 버퍼 쓰기의 반구 환경광과 1/255 안쪽 차가 남습니다.
// 세트 0 = 텍스처 넷(누적·기본색·법선·깊이) + 샘플러, 세트 1 = 프로브 판(probe_layout.glsl, 세트 3 없음). push 는 deferred_lighting 과 같음.
#define YR_LIGHT_NO_INSTANCE
#define YR_PROBE_GI
#include "light_layout.glsl"
#include "lit_types.glsl"
#include "gbuffer.glsl"
#include "probe_sample.glsl"

layout(set = 0, binding = 0) uniform texture2D gbufferTextures[4];   // 누적, 기본색, 법선·거칠기, 깊이
#pragma yr_depth_load(0, 0)   // 원소 3 이 깊이 — 넷 다 texelFetch 만(WebGPU unfilterable-float, 색도 그 자리에 맞음)
layout(set = 0, binding = 1) uniform sampler gbufferSampler;

layout(push_constant) uniform Push {
    vec4 params;   // x 화면 회전, y = 1 이면 클립 z 가 -1~1
} push;

layout(location = 0) in vec2 inClip;
layout(location = 0) out vec4 outColor;

// 4×4 역행렬(deferred_lighting_main.glsl 과 같은 식).
mat4 yrProbeInverse(mat4 m) {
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

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 accum = texelFetch(sampler2D(gbufferTextures[0], gbufferSampler), p, 0);
    vec4 base = texelFetch(sampler2D(gbufferTextures[1], gbufferSampler), p, 0);
    vec4 normalRough = texelFetch(sampler2D(gbufferTextures[2], gbufferSampler), p, 0);
    float depth = texelFetch(sampler2D(gbufferTextures[3], gbufferSampler), p, 0).r;
    if (depth <= 0.0) {   // 역 Z 의 먼 면: 그린 것이 없음 — 누적 그대로
        outColor = accum;
        return;
    }
    float z = push.params.y > 0.5 ? depth * 2.0 - 1.0 : depth;
    vec4 w = yrProbeInverse(view.viewProj) * vec4(inClip, z, 1.0);
    vec3 world = w.xyz / w.w;
    vec3 n = yrGBufferDecodeNormal(normalRough.rgb);
    vec3 hemisphere = mix(view.ambientGround.rgb, view.ambientSky.rgb, n.y * 0.5 + 0.5);
    vec3 probe = yrProbeIrradiance(gl_FragCoord.xy, world, n) / YR_PI;
    outColor = vec4(accum.rgb + (probe - hemisphere) * base.rgb, accum.a);
}
