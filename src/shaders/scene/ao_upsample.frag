#version 450
// SSAO 4 단계 업샘플(AmbientOcclusion, yr_ambient_occlusion.h 머리말 "길"): 반 해상도 기록(x 가림, y 뷰 깊이)을 전체 해상도 R8_UNORM 가림으로.
// 픽셀 l 의 반 텍셀 좌표 u = (l − 1) / 2(대표 픽셀 2t + 1 이 텍셀 t 에 바로 맞음), 둘레 넷의 무게 = 쌍선형 × 깊이(1 − |텍셀 깊이 − 깊이| /
// (0.05 × 깊이), 0 아래 자름, 먼 면 텍셀 0). 합이 0 에 가까우면 깊이가 가장 맞는 탭, 그것도 0 이면 쌍선형이 가장 큰 탭 하나.
// 먼 면 픽셀은 1. 결과는 0 ~ 1 로 자름(GTAO 값은 1 을 넘을 수 있음).
#include "ao_layout.glsl"

#define YR_AO_UPSAMPLE_THRESHOLD 0.05

layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) in vec2 inUV;
layout(set = 0, binding = 0) uniform texture2D depthTexture;   // 전체 해상도 깊이(역 Z) — texelFetch 만
#pragma yr_depth_load(0, 0)
layout(set = 0, binding = 1) uniform texture2D aoTexture;      // 이번 기록(반 해상도)
layout(set = 0, binding = 2) uniform sampler pointSampler;
layout(location = 0) out float outAO;

void main() {
    ivec2 fs = textureSize(sampler2D(depthTexture, pointSampler), 0);
    ivec2 hs = textureSize(sampler2D(aoTexture, pointSampler), 0);
    ivec2 pp = ivec2(gl_FragCoord.xy);
    float d = texelFetch(sampler2D(depthTexture, pointSampler), pp, 0).r;
    if (d <= 0.0) {
        outAO = 1.0;
        return;
    }
    float z = (view.view * vec4(yrDepthToWorld(vec2(pp) + 0.5, d), 1.0)).z;
    vec2 u = (vec2(pp) - 1.0) * 0.5;
    vec2 b = floor(u);
    vec2 f = u - b;
    float sum = 0.0, total = 0.0;
    float bestFit = 0.0, bestBilinear = -1.0, fitValue = 1.0, bilinearValue = 1.0;
    for (int k = 0; k < 4; ++k) {
        ivec2 q = clamp(ivec2(b) + ivec2(k & 1, k >> 1), ivec2(0), hs - 1);
        vec2 g = texelFetch(sampler2D(aoTexture, pointSampler), q, 0).xy;
        float bilinear = ((k & 1) != 0 ? f.x : 1.0 - f.x) * ((k >> 1) != 0 ? f.y : 1.0 - f.y);
        float fit = g.y > 0.0 ? max(0.0, 1.0 - abs(g.y - z) / (YR_AO_UPSAMPLE_THRESHOLD * z)) : 0.0;
        float w = bilinear * fit;
        sum += w * g.x;
        total += w;
        if (fit > bestFit) { bestFit = fit; fitValue = g.x; }
        if (bilinear > bestBilinear) { bestBilinear = bilinear; bilinearValue = g.x; }
    }
    float ao = total > 1e-4 ? sum / total : (bestFit > 0.0 ? fitValue : bilinearValue);
    outAO = clamp(ao, 0.0, 1.0);
}
