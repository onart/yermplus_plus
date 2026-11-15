#version 450
// SSAO 3 단계 시간 누적(AmbientOcclusion, yr_ambient_occlusion.h 머리말 "시간"): 반 해상도 흐림 결과를 지난 기록과 섞어 기록 패스에 씁니다.
//   재투영  반 텍셀 t 의 대표 픽셀(min(2t + 1, 입력 − 1))의 모션 m(픽셀, 지난 − 이번)으로 지난 반 해상도 연속 좌표
//           = t + 0.5 + m / 2. 기록을 쌍선형으로 읽습니다(정지 화면은 텍셀 가운데라 그대로).
//   거절    기록 없음(push z < 0)·화면 밖·기록 뷰 깊이 ≤ 0·|기록 깊이 − 깊이| > 0.1 × 깊이 이면 이번 값만.
//   섞기    x = mix(기록, 이번, a), y = 이번 뷰 깊이.
// push.params: z = 이번 가중 a(음수면 기록 없음), w = 1 이면 모션이 G·B 칸(gbufferMotion), 0 이면 R·G 칸.

#define YR_AO_HISTORY_THRESHOLD 0.1

layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) in vec2 inUV;
layout(set = 0, binding = 0) uniform texture2D currentTexture;   // 흐림 결과
layout(set = 0, binding = 1) uniform texture2D motionTexture;    // 전체 해상도 모션
layout(set = 0, binding = 2) uniform texture2D historyTexture;   // 지난 기록
layout(set = 0, binding = 3) uniform sampler pointSampler;
layout(set = 0, binding = 4) uniform sampler linearSampler;
layout(location = 0) out vec2 outAO;

void main() {
    ivec2 hs = textureSize(sampler2D(currentTexture, pointSampler), 0);
    ivec2 pt = ivec2(gl_FragCoord.xy);
    vec2 c = texelFetch(sampler2D(currentTexture, pointSampler), pt, 0).xy;
    if (c.y <= 0.0 || push.params.z < 0.0) {
        outAO = c;
        return;
    }
    ivec2 fs = textureSize(sampler2D(motionTexture, pointSampler), 0);
    ivec2 lp = min(pt * 2 + 1, fs - 1);
    vec4 mm = texelFetch(sampler2D(motionTexture, pointSampler), lp, 0);
    vec2 m = push.params.w > 0.5 ? mm.yz : mm.xy;
    vec2 prev = vec2(pt) + 0.5 + m * 0.5;
    if (prev.x < 0.0 || prev.y < 0.0 || prev.x > float(hs.x) || prev.y > float(hs.y)) {
        outAO = c;
        return;
    }
    vec2 uv = prev / vec2(hs);
    vec2 h = textureLod(sampler2D(historyTexture, linearSampler), uv, 0.0).xy;
    if (!(h.y > 0.0) || abs(h.y - c.y) > YR_AO_HISTORY_THRESHOLD * c.y) {
        outAO = c;
        return;
    }
    outAO = vec2(mix(h.x, c.x, push.params.z), c.y);
}
