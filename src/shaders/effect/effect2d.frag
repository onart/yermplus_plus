#version 450
// 2D 이펙트 조각 셰이더: 텍스처 × 머티리얼 색 × 파티클 색을 미리 곱한 알파로 냅니다(블렌드는 AlphaBlend::pma 하나).
// 더하기 정도 k 는 바탕을 가리는 알파만 (1 − k) 배로 줄입니다: 0 이면 보통, 1 이면 바탕 + 색.
#include "yr_shader.glsl"

layout(set = 2, binding = 0, std140) uniform EffectMaterial {
    vec4 color;    // 곱하지 않은 알파
    vec4 params;   // (텍스처가 미리 곱한 알파면 1, 0, 0, 0)
} material;
layout(set = 2, binding = 1) uniform texture2D colorTexture;
layout(set = 2, binding = 2) uniform sampler colorSampler;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 color;
layout(location = 2) in vec4 state;
layout(location = 0) out vec4 outColor;

void main() {
    vec4 t = texture(sampler2D(colorTexture, colorSampler), uv);
    vec4 tint = material.color * color;
    float a = t.a * tint.a;
    outColor = vec4(t.rgb * mix(t.a, 1.0, material.params.x) * tint.rgb * tint.a, a * (1.0 - state.x));
}
