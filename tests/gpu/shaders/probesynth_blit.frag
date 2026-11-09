#version 450
// probesynth 블록의 프로브 부분: 프로브 판 Lit 이 그린 HDR 타깃을 블록 타깃의 사각형에 1:1 로 옮깁니다(정점 ktx2.vert, 가장 가까움).
layout(set = 0, binding = 0) uniform texture2D hdr;
layout(set = 0, binding = 1) uniform sampler nearestSampler;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = vec4(texture(sampler2D(hdr, nearestSampler), uv).rgb, 1.0);
}
