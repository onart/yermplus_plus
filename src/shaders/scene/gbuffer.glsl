// deferred G 버퍼의 담기·풀기(yr_lit.h 머리말 "G 버퍼"). G 버퍼 쓰기(lit_gbuffer_main.glsl)와 조명 패스가 같이 씁니다.
// 첨부: 0 누적(HDR RGBA16F / TONEMAPPED RGBA8 sRGB), 1 RGBA8_SRGB 기본색·가림, 2 RGBA8_UNORM 법선·거칠기, 3 RGBA8_UNORM 금속도·모델·방출.
//   2  RGB = 월드 법선 팔면체 x·y 를 12비트씩(R = x 상위 8, G = y 상위 8, B = x 하위 4 << 4 | y 하위 4), A = 거칠기.
//   3  R = 금속도 6비트 << 2 | 셰이딩 모델 2비트(지금 0만), GBA = 방출 RGB(TONEMAPPED 판: sqrt(방출 / YR_GBUFFER_EMISSIVE_MAX), HDR 판 0).
// UNORM 쓰기는 k / 255 를 그대로 내므로(가장 가까운 값으로 반올림) 비트가 정확히 들어갑니다.
#ifndef YR_GBUFFER_GLSL_
#define YR_GBUFFER_GLSL_

// TONEMAPPED 판의 방출 상한(선형, 빛과 같은 단위). 넘으면 잘립니다.
#define YR_GBUFFER_EMISSIVE_MAX 8.0

// 0 이면 +1 인 부호.
vec2 yrGBufferSignNotZero(vec2 v) {
    return vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
}

// 정규화한 법선 → 첨부 2 의 RGB.
vec3 yrGBufferEncodeNormal(vec3 n) {
    vec2 p = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
    if (n.z < 0.0) { p = (1.0 - abs(p.yx)) * yrGBufferSignNotZero(p); }
    uvec2 q = uvec2(clamp(p * 0.5 + 0.5, 0.0, 1.0) * 4095.0 + 0.5);
    return vec3(float(q.x >> 4u), float(q.y >> 4u), float(((q.x & 15u) << 4u) | (q.y & 15u))) / 255.0;
}

// 첨부 2 의 RGB → 정규화한 법선.
vec3 yrGBufferDecodeNormal(vec3 c) {
    uvec3 b = uvec3(c * 255.0 + 0.5);
    vec2 p = vec2(float((b.x << 4u) | (b.z >> 4u)), float((b.y << 4u) | (b.z & 15u))) / 4095.0 * 2.0 - 1.0;
    vec3 n = vec3(p, 1.0 - abs(p.x) - abs(p.y));
    if (n.z < 0.0) { n.xy = (1.0 - abs(n.yx)) * yrGBufferSignNotZero(n.xy); }
    return normalize(n);
}

// 금속도(0~1)·셰이딩 모델(0~3) → 첨부 3 의 R.
float yrGBufferEncodeMetallic(float metallic, uint model) {
    uint m = uint(clamp(metallic, 0.0, 1.0) * 63.0 + 0.5);
    return float((m << 2u) | (model & 3u)) / 255.0;
}

// 첨부 3 의 R → 금속도.
float yrGBufferDecodeMetallic(float r) {
    return float(uint(r * 255.0 + 0.5) >> 2u) / 63.0;
}

// 첨부 3 의 R → 셰이딩 모델.
uint yrGBufferDecodeModel(float r) {
    return uint(r * 255.0 + 0.5) & 3u;
}

// 방출(선형) → 첨부 3 의 GBA(TONEMAPPED 판).
vec3 yrGBufferEncodeEmissive(vec3 e) {
    return sqrt(clamp(e / YR_GBUFFER_EMISSIVE_MAX, 0.0, 1.0));
}

// 첨부 3 의 GBA → 방출(선형).
vec3 yrGBufferDecodeEmissive(vec3 c) {
    return c * c * YR_GBUFFER_EMISSIVE_MAX;
}

#endif
