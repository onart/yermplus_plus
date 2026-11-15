#version 450
// ssao 블록 찍는 패스: SSAO 결과(R8, 타깃과 같은 크기)를 (가림, 가림, 가림, 1) 로.
layout(set = 0, binding = 0) uniform texture2D aoTexture;
layout(set = 0, binding = 1) uniform sampler pointSampler;
layout(location = 0) out vec4 outColor;

void main() {
    float a = texelFetch(sampler2D(aoTexture, pointSampler), ivec2(gl_FragCoord.xy), 0).r;
    outColor = vec4(a, a, a, 1.0);
}
