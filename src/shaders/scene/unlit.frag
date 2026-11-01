#version 450
// 빌트인 unlit 조각 셰이더: 머티리얼 색 × 텍스처.
#include "unlit_layout.glsl"

layout(location = 0) in vec2 uv;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(sampler2D(colorTexture, colorSampler), uv) * material.color;
}
