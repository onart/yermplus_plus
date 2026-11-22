// 빌트인 조명 패스(DeferredLighting, yr_lit.h 머리말 "조명 패스")의 조각 셰이더 main. 사슬 서브패스에서 G 버퍼 첨부 1~3 과 깊이를
// 입력으로 읽어(gbuffer.glsl 로 풂) 표면을 복원하고, forward(lit_main.glsl)와 같은 빛 돌기·조명 조각(lit_lighting.glsl)을 씁니다.
// 세트 0 = 입력 첨부(1·2·3 + 깊이), 세트 1 = 보기(light_layout.glsl, 세트 3 없음). push.params: x = 화면 회전, y = 1 이면 클립 z 가 -1~1.
// 매크로(넣기 전에 정함): YR_LIT_TONEMAP(TONEMAPPED 판 — 환경광·방출까지 더해 톤 매핑, 누적 첨부 0 에 그대로 씀),
//   YR_LIT_ENCODE(UNORM 누적이면 sRGB 인코딩), YR_LIGHT_CLUSTERS(forward+ 판),
//   YR_VISIBILITY_CUSTOM(가시성 조각 visibility_shadowmap.glsl 을 넣지 않음 — 윗단이 yrVisibility 를 정의),
//   YR_RAY_MASK(마스크 판, spec-09d RTD-b: 사슬을 나눈 뒤의 보통 패스 — 세트 0 이 G 버퍼 텍스처 넷(기본색·법선·재질·깊이) + 점 샘플러이고
//   픽셀 그대로 읽음, 세트 1 은 마스크 판(YR_LIGHT_CLUSTERS 면 forward+ 마스크 판), 가시성은 visibility_raymask.glsl 을 빛 번호로).
//   YR_SCREEN_CONTACT(접촉 판, spec-09c RT4f — yr_lit.h 머리말 "접촉 판 deferred": 마스크 판과 같이 나눈 보통 패스·세트 0 이고 세트 1 은 접촉
//   화면 공간 판, 가시성 = 그림자 맵 × 접촉 마스크의 빛 채널).
//   HDR 판은 빛만 내고 파이프라인이 누적에 더합니다(환경광·방출은 G 버퍼 쓰기가 먼저 씀).
#define YR_LIGHT_NO_INSTANCE
#ifdef YR_RAY_MASK
#define YR_VISIBILITY_CUSTOM
#endif
#include "light_layout.glsl"
#include "lit_types.glsl"
#include "gbuffer.glsl"
#include "tonemap.glsl"
#include "lit_lighting.glsl"
#ifdef YR_RAY_MASK
#include "visibility_raymask.glsl"
#elif !defined(YR_VISIBILITY_CUSTOM)
#include "visibility_shadowmap.glsl"
#endif

#if defined(YR_RAY_MASK) || defined(YR_SCREEN_CONTACT)
layout(set = 0, binding = 0) uniform texture2D gbufferTextures[4];   // 기본색, 법선·거칠기, 재질, 깊이
#pragma yr_depth_load(0, 0)   // 원소 3 이 깊이 — 넷 다 texelFetch 만(WebGPU unfilterable-float, 색도 그 자리에 맞음)
layout(set = 0, binding = 1) uniform sampler gbufferSampler;
#else
YR_INPUT_ATTACHMENTS(0, 0xE)
YR_INPUT_DEPTH(0)
#endif

layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) in vec2 inClip;
layout(location = 0) out vec4 outColor;

// 4×4 역행렬(여인수). 모든 대상(WGSL 포함)에서 같은 식으로 셈하려고 손으로 둡니다.
mat4 yrInverse(mat4 m) {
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
#if defined(YR_RAY_MASK) || defined(YR_SCREEN_CONTACT)
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 base = texelFetch(sampler2D(gbufferTextures[0], gbufferSampler), p, 0);
    vec4 normalRough = texelFetch(sampler2D(gbufferTextures[1], gbufferSampler), p, 0);
    vec4 material = texelFetch(sampler2D(gbufferTextures[2], gbufferSampler), p, 0);
    float depth = texelFetch(sampler2D(gbufferTextures[3], gbufferSampler), p, 0).r;
#else
    float depth = YR_INPUT_DEPTH_LOAD();
    vec4 base = YR_INPUT_ATTACHMENT_LOAD(1);
    vec4 normalRough = YR_INPUT_ATTACHMENT_LOAD(2);
    vec4 material = YR_INPUT_ATTACHMENT_LOAD(3);
#endif
    if (depth <= 0.0) {   // 역 Z 의 먼 면(지운 값): 그린 것이 없음
#ifdef YR_LIT_TONEMAP
        discard;
#else
        outColor = vec4(0.0);
        return;
#endif
    }
    float z = push.params.y > 0.5 ? depth * 2.0 - 1.0 : depth;
    vec4 w = yrInverse(view.viewProj) * vec4(inClip, z, 1.0);

    YrSurface s;
    s.world = w.xyz / w.w;
    s.normal = yrGBufferDecodeNormal(normalRough.rgb);
    s.view = yrViewDirection(s.world);
    s.uv = vec2(0.0);
    s.baseColor = base.rgb;
    s.alpha = 1.0;
    s.metallic = yrGBufferDecodeMetallic(material.r);
    s.roughness = clamp(normalRough.a, 0.045, 1.0);
    s.emissive = yrGBufferDecodeEmissive(material.gba);

    vec3 color = vec3(0.0);
#ifdef YR_RAY_MASK
    YrRayMaskTaps rayMaskTaps = yrRayMaskTaps(gl_FragCoord.xy, s.world, s.normal);   // 마스크 안내도 G 버퍼 법선(입력 부호화 GBUFFER)
#define YR_DEFERRED_VISIBILITY(light, number) yrRayMaskVisibility(rayMaskTaps, number)
#elif defined(YR_SCREEN_CONTACT)
#define YR_DEFERRED_VISIBILITY(light, number) (yrVisibility(light, s.world, s.normal) * yrScreenContactShadow(gl_FragCoord.xy, light))
#else
#define YR_DEFERRED_VISIBILITY(light, number) yrVisibility(light, s.world, s.normal)
#endif
#ifdef YR_LIGHT_CLUSTERS
    uint directional = yrDirectionalLightCount();
    for (uint i = 0u; i < directional; ++i) {
        vec3 l;
        vec3 radiance = yrLightIncoming(view.lights[i], s.world, l) * YR_DEFERRED_VISIBILITY(view.lights[i], i);
        color += yrLitLight(s, l, radiance);
    }
    uint cluster = yrClusterIndex(s.world);
    uint count = yrClusterLightCount(cluster);
    for (uint j = 0u; j < count; ++j) {
        uint index;   // 빛 배열 번호(빛 번호 = 방향광 수 + 이것 — 마스크 판)
        YrLight light = yrClusterLight(cluster, j, index);
        vec3 l;
        vec3 radiance = yrLightIncoming(light, s.world, l) * YR_DEFERRED_VISIBILITY(light, directional + index);
        color += yrLitLight(s, l, radiance);
    }
#else
    uint count = yrLightCount();
    for (uint i = 0u; i < count; ++i) {
        vec3 l;
        vec3 radiance = yrLightIncoming(view.lights[i], s.world, l) * YR_DEFERRED_VISIBILITY(view.lights[i], i);
        color += yrLitLight(s, l, radiance);
    }
#endif

#ifdef YR_LIT_TONEMAP
    color += yrLitAmbient(s) * base.a;
    color += s.emissive;
    color = yrToneMap(color, view.toneMap.x, int(view.toneMap.y + 0.5));
#ifdef YR_LIT_ENCODE
    color = yrEncodeSrgb(color);
#endif
    outColor = vec4(color, 1.0);
#else
    outColor = vec4(color, 0.0);
#endif
}
