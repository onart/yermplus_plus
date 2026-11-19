#version 450
// SSR 3 단계 풀기(ScreenSpaceReflection, yr_screen_reflection.h 머리말 "풀기"): 반 해상도 기록(rgb = 믿음을 곱한 반사색, a = 믿음)을 전체 해상도로.
// 픽셀 p 의 반 텍셀 좌표 u = (p − 1) / 2, 반지름 ρ = 2 × 거칠기 / 문턱(반 텍셀), 탭 q 의 무게 = 축마다 max(0, 1 − |q − u| / (ρ + 1)) ×
// 깊이 맞음(1 − |대표 픽셀 뷰 깊이 − 뷰 깊이| / (0.05 × 뷰 깊이), 0 아래 자름, 먼 면 0). 합이 0 에 가까우면 깊이가 가장 맞는 탭, 그것도 0 이면
// 천막 무게가 가장 큰 탭 하나. 결과에 거칠기 섞기 clamp((문턱 − 거칠기) / 폭, 0, 1)(폭 0 이면 1)을 곱함. 먼 면·거칠기 ≥ 문턱은 0.
// push.params: x = 1 이면 표면이 G 버퍼 꼴, z = 문턱, w = 섞는 폭.
#include "ssr_layout.glsl"

#define YR_SSR_DEPTH_THRESHOLD 0.05

layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) in vec2 inUV;
layout(set = 0, binding = 0) uniform texture2D pyramidTexture;    // 수준 0 = 깊이(두 꼴 모두 (0, 0) 자리) — texelFetch 만
layout(set = 0, binding = 1) uniform texture2D surfaceTexture;
layout(set = 0, binding = 2) uniform texture2D reflectionTexture; // 이번 기록(반 해상도)
layout(set = 0, binding = 3) uniform sampler pointSampler;
layout(location = 0) out vec4 outColor;

void main() {
    ivec2 fs = textureSize(sampler2D(surfaceTexture, pointSampler), 0);
    ivec2 hs = textureSize(sampler2D(reflectionTexture, pointSampler), 0);
    ivec2 pp = ivec2(gl_FragCoord.xy);
    outColor = vec4(0.0);
    float d = texelFetch(sampler2D(pyramidTexture, pointSampler), pp, 0).r;
    if (d <= 0.0) { return; }
    float cutoff = push.params.z;
    float rough = yrSsrSurface(texelFetch(sampler2D(surfaceTexture, pointSampler), pp, 0), push.params.x > 0.5).w;
    if (rough >= cutoff) { return; }
    float fade = push.params.w > 0.0 ? clamp((cutoff - rough) / push.params.w, 0.0, 1.0) : 1.0;
    float z = (view.view * vec4(yrDepthToWorld(vec2(pp) + 0.5, d), 1.0)).z;
    float rho = 2.0 * rough / cutoff;
    vec2 u = (vec2(pp) - 1.0) * 0.5;
    ivec2 b = ivec2(floor(u));
    int reach = int(ceil(rho)) + 1;
    vec4 sum = vec4(0.0), fitValue = vec4(0.0), tentValue = vec4(0.0);
    float total = 0.0, bestFit = 0.0, bestTent = -1.0;
    for (int dy = 1 - reach; dy <= reach; ++dy) {
        for (int dx = 1 - reach; dx <= reach; ++dx) {
            ivec2 q = b + ivec2(dx, dy);
            if (q.x < 0 || q.y < 0 || q.x >= hs.x || q.y >= hs.y) { continue; }
            float tent = max(0.0, 1.0 - abs(float(q.x) - u.x) / (rho + 1.0)) * max(0.0, 1.0 - abs(float(q.y) - u.y) / (rho + 1.0));
            if (!(tent > 0.0)) { continue; }
            ivec2 lq = min(q * 2 + 1, fs - 1);
            float dq = texelFetch(sampler2D(pyramidTexture, pointSampler), lq, 0).r;
            float fit = 0.0;
            if (dq > 0.0) {
                float zq = (view.view * vec4(yrDepthToWorld(vec2(lq) + 0.5, dq), 1.0)).z;
                fit = max(0.0, 1.0 - abs(zq - z) / (YR_SSR_DEPTH_THRESHOLD * z));
            }
            vec4 v = texelFetch(sampler2D(reflectionTexture, pointSampler), q, 0);
            float w = tent * fit;
            sum += w * v;
            total += w;
            if (fit > bestFit) { bestFit = fit; fitValue = v; }
            if (tent > bestTent) { bestTent = tent; tentValue = v; }
        }
    }
    vec4 r = total > 1e-4 ? sum / total : (bestFit > 0.0 ? fitValue : tentValue);
    outColor = r * fade;
}
