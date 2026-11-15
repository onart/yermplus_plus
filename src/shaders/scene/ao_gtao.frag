#version 450
// SSAO 1 단계 GTAO(AmbientOcclusion, yr_ambient_occlusion.h 머리말 "GTAO"). 반 해상도 타깃 RG16_FLOAT 에 x = 가림(조각 둘의 평균, 1 = 열림,
// 기울어진 면은 1 을 넘을 수 있음), y = 뷰 공간 깊이(view.view 의 z, 먼 면 0)를 씁니다.
//   대표 픽셀  반 텍셀 t → min(2t + 1, 입력 − 1)(ao_layout.glsl "좌표"). 월드 점 P = 깊이 → 월드(view_ray.glsl), 보는 쪽 V = 같은
//             픽셀의 near 점 − P(정규화 — 원근·직교 모두).
//   조각      방향 φ_i = (i + 잡음) π / 2(i = 0, 1, 픽셀 좌표). 조각 면의 월드 방향 = 한 픽셀 옆 같은 깊이 점 − P 에서 V 성분을 뺀 것.
//             법선을 조각 면에 투영해 각 n(+ 방향 쪽 +)과 길이 |n_p| 를 구하고, 양쪽 지평선 cos 을 낮은 지평선(n ± π/2)에서 시작해 걸음마다
//             표본 점의 cos(V, 표본 − P) 로 올림(반지름 끝 40 % 에서 낮은 지평선 쪽으로 섞어 줄임). 먼 면·화면 밖 표본은 건너뜀.
//             조각 값 = |n_p| (a0 + a1), a = (cos n + 2h sin n − cos(2h − n)) / 4, h 는 n ± π/2 안으로 자름(XeGTAO 와 같은 식).
//   걸음      s_j = 1 + (j + 잡음') / 걸음 수 × (화면 반지름 − 1) 픽셀(j = 0 ~ 걸음 − 1). 화면 반지름 = P 에서 V 에 수직으로 반지름만큼 옮긴 점의
//             픽셀 거리, 1 아래면 열림(1), 128 에서 자름.
// push.params: z = 반지름(월드), w = (걸음 − 1) | 법선 부호화(G 버퍼면 16) | 잡음 번호 << 5.
#include "ao_layout.glsl"
#include "gbuffer.glsl"

#define YR_AO_PI 3.14159265358979
#define YR_AO_SLICES 2
#define YR_AO_FALLOFF 0.4
#define YR_AO_MAX_PIXELS 128.0

layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) in vec2 inUV;   // 정점 출력과 서명을 맞춤(쓰지 않음)
layout(set = 0, binding = 0) uniform texture2D depthTexture;    // 역 Z — texelFetch 만
#pragma yr_depth_load(0, 0)
layout(set = 0, binding = 1) uniform texture2D normalTexture;
layout(set = 0, binding = 2) uniform sampler pointSampler;
layout(location = 0) out vec2 outAO;

void main() {
    ivec2 size = textureSize(sampler2D(depthTexture, pointSampler), 0);
    ivec2 pt = ivec2(gl_FragCoord.xy);
    ivec2 lp = min(pt * 2 + 1, size - 1);
    float depth = texelFetch(sampler2D(depthTexture, pointSampler), lp, 0).r;
    if (depth <= 0.0) {   // 먼 면: 그린 것 없음
        outAO = vec2(1.0, 0.0);
        return;
    }
    vec2 center = vec2(lp) + 0.5;
    vec3 P = yrDepthToWorld(center, depth);
    float viewDepth = (view.view * vec4(P, 1.0)).z;
    vec3 V = yrDepthToWorld(center, 1.0) - P;
    float vl = length(V);
    uint code = uint(push.params.w + 0.5);
    float radius = push.params.z;
    if (!(vl > 1e-6) || !(viewDepth > 0.0)) {
        outAO = vec2(1.0, max(viewDepth, 0.0));
        return;
    }
    V /= vl;
    vec4 e = texelFetch(sampler2D(normalTexture, pointSampler), lp, 0);
    vec3 n;
    if ((code & 16u) == 0u) {   // 팔면체 [-1, 1]²(lit_depth_normal.frag)
        n = vec3(e.xy, 1.0 - abs(e.x) - abs(e.y));
        if (n.z < 0.0) { n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0); }
        n = normalize(n);
    }
    else {
        n = yrGBufferDecodeNormal(e.rgb);
    }
    uint steps = (code & 15u) + 1u;
    uint frame = code >> 5u;
    // 화면 반지름(픽셀)
    vec3 T = normalize(cross(V, abs(V.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    vec4 c0 = view.viewProj * vec4(P, 1.0);
    vec4 c1 = view.viewProj * vec4(P + T * radius, 1.0);
    vec2 dp = (c1.xy / c1.w - c0.xy / c0.w) / abs(view.pixelToNdc.xy);
    float rpx = length(dp);
    if (!(rpx >= 1.0)) {
        outAO = vec2(1.0, viewDepth);
        return;
    }
    rpx = min(rpx, YR_AO_MAX_PIXELS);
    uint h = yrAoHash(uvec2(pt), frame);
    float sliceNoise = float(h & 0xFFFFu) / 65536.0;
    float stepNoise = float(h >> 16u) / 65536.0;
    float visibility = 0.0;
    for (int i = 0; i < YR_AO_SLICES; ++i) {
        float phi = (float(i) + sliceNoise) * (YR_AO_PI / float(YR_AO_SLICES));
        vec2 dir = vec2(cos(phi), sin(phi));
        vec3 D = yrDepthToWorld(center + dir, depth) - P;
        vec3 dirV = D - V * dot(D, V);
        float dl = length(dirV);
        if (!(dl > 0.0)) { visibility += 1.0; continue; }
        dirV /= dl;
        vec3 axis = cross(dirV, V);
        vec3 np = n - axis * dot(n, axis);
        float npl = length(np);
        if (!(npl > 1e-6)) { continue; }
        float cosN = clamp(dot(np, V) / npl, -1.0, 1.0);
        float nAng = (dot(np, dirV) >= 0.0 ? 1.0 : -1.0) * acos(cosN);
        float low0 = cos(nAng + YR_AO_PI * 0.5);
        float low1 = cos(nAng - YR_AO_PI * 0.5);
        float hc0 = low0, hc1 = low1;
        for (uint j = 0u; j < steps; ++j) {
            float s = 1.0 + (float(j) + stepNoise) / float(steps) * (rpx - 1.0);
            for (int k = 0; k < 2; ++k) {
                ivec2 q = ivec2(floor(center + (k == 0 ? dir : -dir) * s));
                if (q.x < 0 || q.y < 0 || q.x >= size.x || q.y >= size.y) { continue; }
                float dq = texelFetch(sampler2D(depthTexture, pointSampler), q, 0).r;
                if (dq <= 0.0) { continue; }
                vec3 H = yrDepthToWorld(vec2(q) + 0.5, dq) - P;
                float hl = length(H);
                if (!(hl > 1e-6)) { continue; }
                float w = clamp((radius - hl) / (YR_AO_FALLOFF * radius), 0.0, 1.0);
                float shc = dot(H, V) / hl;
                if (k == 0) { hc0 = max(hc0, mix(low0, shc, w)); }
                else { hc1 = max(hc1, mix(low1, shc, w)); }
            }
        }
        float h0 = -acos(clamp(hc1, -1.0, 1.0));
        float h1 = acos(clamp(hc0, -1.0, 1.0));
        h0 = nAng + max(h0 - nAng, -YR_AO_PI * 0.5);
        h1 = nAng + min(h1 - nAng, YR_AO_PI * 0.5);
        float sn = sin(nAng);
        float a0 = (cosN + 2.0 * h0 * sn - cos(2.0 * h0 - nAng)) * 0.25;
        float a1 = (cosN + 2.0 * h1 * sn - cos(2.0 * h1 - nAng)) * 0.25;
        visibility += npl * (a0 + a1);
    }
    outAO = vec2(visibility / float(YR_AO_SLICES), viewDepth);
}
