#version 450
#include "yr_shader.glsl"

// 텍스처 배열 + 샘플러 하나. GL·GLES·WebGL 에서는 결합 샘플러 배열(yr_cs0[4]) 하나가 됩니다.
// WebGPU 코어에는 디스크립터 배열이 없어 WGSL 블롭은 만들지 않습니다.
layout(set = 0, binding = 0) uniform texture2D layers[4];
layout(set = 0, binding = 1) uniform sampler layerSampler;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main() {
    vec4 a = texture(sampler2D(layers[0], layerSampler), uv);
    vec4 b = texture(sampler2D(layers[3], layerSampler), uv);
    outColor = a + b;
}
