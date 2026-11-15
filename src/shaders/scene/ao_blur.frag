#version 450
// SSAO 2 단계 흐림(AmbientOcclusion, yr_ambient_occlusion.h 머리말 "길"): 반 해상도 GTAO 결과(x 가림, y 뷰 깊이)를 5 × 5 깊이 가중으로 흐립니다.
// 무게 = max(0, 1 − |이웃 깊이 − 깊이| / (0.05 × 깊이)), 먼 면 이웃은 뺌, 먼 면 픽셀은 그대로. 이웃은 행 순서로 돕니다(FragCoord 행 그대로).
// 결과 y = 이 텍셀의 뷰 깊이.

#define YR_AO_BLUR_THRESHOLD 0.05

layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) in vec2 inUV;
layout(set = 0, binding = 0) uniform texture2D aoTexture;
layout(set = 0, binding = 1) uniform sampler pointSampler;
layout(location = 0) out vec2 outAO;

void main() {
    ivec2 size = textureSize(sampler2D(aoTexture, pointSampler), 0);
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec2 c = texelFetch(sampler2D(aoTexture, pointSampler), p, 0).xy;
    if (c.y <= 0.0) {
        outAO = c;
        return;
    }
    float sum = 0.0, wsum = 0.0;
    for (int dy = -2; dy <= 2; ++dy) {
        int ly = p.y + dy;
        if (ly < 0 || ly >= size.y) { continue; }
        for (int dx = -2; dx <= 2; ++dx) {
            int x = p.x + dx;
            if (x < 0 || x >= size.x) { continue; }
            vec2 g = texelFetch(sampler2D(aoTexture, pointSampler), ivec2(x, ly), 0).xy;
            if (g.y <= 0.0) { continue; }
            float w = max(0.0, 1.0 - abs(g.y - c.y) / (YR_AO_BLUR_THRESHOLD * c.y));
            sum += w * g.x;
            wsum += w;
        }
    }
    outAO = vec2(sum / wsum, c.y);
}
