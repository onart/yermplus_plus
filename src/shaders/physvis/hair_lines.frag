#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 다발 번호와 깊이에서 경계를 찾아 선을 그음(HairLines). 선은 앞에 있는 쪽의 안쪽에 긋고, 그 머리카락의 깊이를 내어 장면의 얼굴·손이 가림.
layout(push_constant) uniform Push {
    vec4 params;        // y = 0 모두·1 덮개의 뒤만·2 앞만, z = 겹친 다발 사이에 선이 생기는 깊이 차, w = 가까운 평면
    vec4 line;          // 색(타깃에 쓸 값), w = 굵기(픽셀)
} pc;
layout(set = 0, binding = 0) uniform texture2D idTexture;
layout(set = 0, binding = 1) uniform texture2D depthTexture;    // 역 Z — texelFetch 만
#pragma yr_depth_load(0, 1)
layout(set = 0, binding = 2) uniform sampler pointSampler;
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

void main() {
    ivec2 size = textureSize(sampler2D(idTexture, pointSampler), 0), at = ivec2(vUv * vec2(size));
    vec4 id = texelFetch(sampler2D(idTexture, pointSampler), at, 0);
    if (id.a < 0.5 || (pc.params.y > 0.5 && (pc.params.y < 1.5) != (id.b > 0.4))) { discard; }
    if (mod(id.b, 0.5) < 0.12) { discard; }
    float here = texelFetch(sampler2D(depthTexture, pointSampler), at, 0).r, z = pc.params.w / max(here, 1e-6);
    float number = floor(id.r * 255.0 + 0.5) * 256.0 + floor(id.g * 255.0 + 0.5);
    // 다른 다발 사이로 한두 픽셀만 비친 것은 바깥 윤곽이 아니면 선으로 두르지 않음.
    int same = 0;
    for (int i = 0; i < 9; ++i) {
        vec4 other = texelFetch(sampler2D(idTexture, pointSampler), clamp(at + ivec2(i % 3 - 1, i / 3 - 1), ivec2(0), size - 1), 0);
        if (other.a > 0.5 && abs(floor(other.r * 255.0 + 0.5) * 256.0 + floor(other.g * 255.0 + 0.5) - number) < 1.5) { ++same; }
    }
    bool edge = false;
    // 굵기 안의 고리들을 여덟 방향으로. 반 픽셀까지는 한 픽셀 선.
    // 고리와 방향을 한 되풀이로 돎: 되풀이를 둘로 겹치고 cos·sin 으로 이웃을 찾던 꼴은 WebGL 2(ANGLE)에서 굵기와 상관없이 가로로 굵게 잘못 나왔음.
    int rings = clamp(int(pc.line.w + 0.5), 1, 6);
    for (int s = 0; s < 48; ++s) {
        int r = s / 8 + 1, i = s % 8, skew = int(round(float(r) * 0.70710678));
        if (r > rings) { break; }
        ivec2 way = ivec2(i == 2 || i == 6 ? 0 : (i < 2 || i == 7 ? 1 : -1), i == 0 || i == 4 ? 0 : (i < 4 ? 1 : -1));
        ivec2 to = clamp(at + way * (i % 2 == 0 ? r : skew), ivec2(0), size - 1);
        vec4 other = texelFetch(sampler2D(idTexture, pointSampler), to, 0);
        float n = floor(other.r * 255.0 + 0.5) * 256.0 + floor(other.g * 255.0 + 0.5);
        float far = pc.params.w / max(texelFetch(sampler2D(depthTexture, pointSampler), to, 0).r, 1e-6);
        if (other.a < 0.5 || (same >= 5 && abs(n - number) >= 1.5 && far - z > pc.params.z)) { edge = true; break; }
    }
    if (!edge) { discard; }
    outColor = vec4(pc.line.xyz, 1.0);
    gl_FragDepth = min(here * 1.002, 1.0);
}
