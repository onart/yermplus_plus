#version 450
// SSR 2 단계 시간 누적(ScreenSpaceReflection, yr_screen_reflection.h 머리말 "시간"): 반 해상도 걷기 결과를 지난 기록과 섞어 기록 패스에 씁니다.
//   재투영  반 텍셀 t 의 대표 픽셀(min(2t + 1, 입력 − 1))의 모션 m(픽셀, 지난 − 이번)으로 지난 반 해상도 연속 좌표 = t + 0.5 + m / 2, 쌍선형.
//   자르기  기록을 이번 걷기 결과의 3 × 3 최소·최대로 자름(맞음·빗나감이 바뀐 자리의 끌림을 막음).
//   거절    기록 없음(push z < 0)·화면 밖이면 이번 값만.
// push.params: z = 이번 가중 a(음수면 기록 없음), w = 1 이면 모션이 G·B 칸(gbufferMotion), 0 이면 R·G 칸.

layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) in vec2 inUV;
layout(set = 0, binding = 0) uniform texture2D currentTexture;   // 걷기 결과
layout(set = 0, binding = 1) uniform texture2D motionTexture;    // 전체 해상도 모션
layout(set = 0, binding = 2) uniform texture2D historyTexture;   // 지난 기록
layout(set = 0, binding = 3) uniform sampler pointSampler;
layout(set = 0, binding = 4) uniform sampler linearSampler;
layout(location = 0) out vec4 outColor;

void main() {
    ivec2 hs = textureSize(sampler2D(currentTexture, pointSampler), 0);
    ivec2 pt = ivec2(gl_FragCoord.xy);
    vec4 c = texelFetch(sampler2D(currentTexture, pointSampler), pt, 0);
    if (push.params.z < 0.0) {
        outColor = c;
        return;
    }
    ivec2 fs = textureSize(sampler2D(motionTexture, pointSampler), 0);
    ivec2 lp = min(pt * 2 + 1, fs - 1);
    vec4 mm = texelFetch(sampler2D(motionTexture, pointSampler), lp, 0);
    vec2 m = push.params.w > 0.5 ? mm.yz : mm.xy;
    vec2 prev = vec2(pt) + 0.5 + m * 0.5;
    if (prev.x < 0.0 || prev.y < 0.0 || prev.x > float(hs.x) || prev.y > float(hs.y)) {
        outColor = c;
        return;
    }
    vec4 lo = c, hi = c;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            ivec2 q = clamp(pt + ivec2(dx, dy), ivec2(0), hs - 1);
            vec4 v = texelFetch(sampler2D(currentTexture, pointSampler), q, 0);
            lo = min(lo, v);
            hi = max(hi, v);
        }
    }
    vec4 h = clamp(textureLod(sampler2D(historyTexture, linearSampler), prev / vec2(hs), 0.0), lo, hi);
    outColor = mix(h, c, push.params.z);
}
