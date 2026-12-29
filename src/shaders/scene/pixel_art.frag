#version 450
// 픽셀 하나에 드는 표본들을 정한 색으로 맞춘 뒤 가장 많은 색을 고름(PixelArt, yr_pixel_art.h). 원본도 결과도 오프스크린이라 행의 차례가 같음.
layout(push_constant) uniform Push { ivec4 counts; } pc;     // 표본(한 변), 팔레트 색 수, 성분마다의 단계 수, 지난 결과의 색에 더 줄 표
layout(set = 0, binding = 0, std140) uniform Palette { vec4 colors[64]; } palette;
layout(set = 0, binding = 1) uniform texture2D sourceTexture;
layout(set = 0, binding = 2) uniform texture2D previousTexture;
layout(set = 0, binding = 3) uniform sampler pointSampler;
layout(location = 0) out vec4 outColor;

// 눈에 가까운 정도: 밝기에 크게 듣는 성분에 무게.
float apart(vec3 a, vec3 b) {
    vec3 d = a - b;
    return dot(d * d, vec3(3.0, 5.0, 2.0));
}

// 색을 묶음의 번호로 맞춤(빈 표본은 -1). 단계가 없으면 굵게 묶기만 하고 색은 그대로 둠.
int settle(inout vec4 c) {
    int key = -1;
    if (c.a < 0.5) { return key; }
    if (pc.counts.y > 0) {
        float best = 1e9;
        for (int k = 0; k < pc.counts.y; ++k) {
            float d = apart(c.rgb, palette.colors[k].rgb);
            if (d < best) { best = d; key = k; }
        }
        c.rgb = palette.colors[key].rgb;
        return key;
    }
    float steps = pc.counts.z > 0 ? float(pc.counts.z - 1) : 12.0;
    ivec3 q = ivec3(floor(clamp(c.rgb, 0.0, 1.0) * steps + 0.5));
    if (pc.counts.z > 0) { c.rgb = vec3(q) / steps; }
    return (q.r * 256 + q.g) * 256 + q.b;
}

void main() {
    int n = pc.counts.x, total = n * n;
    ivec2 from = ivec2(gl_FragCoord.xy) * n;
    int keys[16];
    vec3 colors[16];
    for (int i = 0; i < total; ++i) {
        vec4 c = texelFetch(sampler2D(sourceTexture, pointSampler), from + ivec2(i % n, i / n), 0);
        keys[i] = settle(c);
        colors[i] = c.rgb;
    }
    int before = -2;
    if (pc.counts.w > 0) {
        vec4 c = texelFetch(sampler2D(previousTexture, pointSampler), ivec2(gl_FragCoord.xy), 0);
        before = settle(c);
    }
    int most = 0, winner = -1;
    vec3 chosen = vec3(0.0);
    for (int i = 0; i < total; ++i) {
        int count = 0, extra = keys[i] == before ? pc.counts.w : 0;
        vec3 sum = vec3(0.0);
        for (int k = 0; k < total; ++k) {
            if (keys[k] == keys[i]) { ++count; sum += colors[k]; }
        }
        if (count + extra > most) { most = count + extra; winner = keys[i]; chosen = sum / float(count); }
    }
    outColor = winner < 0 ? vec4(0.0) : vec4(chosen, 1.0);
}
