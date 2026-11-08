#version 450
// 빌트인 스프라이트 조각 셰이더: 텍스처 × 머티리얼 색 × 스프라이트 색.
#include "yr_shader.glsl"

layout(set = 2, binding = 0, std140) uniform SpriteMaterial {
    vec4 color;
} material;
layout(set = 2, binding = 1) uniform texture2D colorTexture;
layout(set = 2, binding = 2) uniform sampler colorSampler;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 color;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(sampler2D(colorTexture, colorSampler), uv) * material.color * color;
}
