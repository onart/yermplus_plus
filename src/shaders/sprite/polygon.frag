#version 450
// 빌트인 다각형 조각 셰이더(scene/yr_shape2d.h): 정점 색 × 머티리얼 색을 미리 곱한 알파로. 프린지의 알파는 정점에서 보간됩니다.
#include "yr_shader.glsl"

layout(set = 2, binding = 0, std140) uniform PolygonMaterial {
    vec4 color;
} material;

layout(location = 0) in vec4 color;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 k = color * material.color;
    outColor = vec4(k.rgb * k.a, k.a);
}
