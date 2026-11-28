// 빌트인 다각형 조각 셰이더(scene/yr_shape2d.h): 정점 색 × 머티리얼 색을 미리 곱한 알파로. 프린지의 알파는 정점에서 보간됩니다.
#include "yr_shader.glsl"
#ifdef YR_GRADIENT
#include "gradient.glsl"
#endif

layout(set = 2, binding = 0, std140) uniform PolygonMaterial {
    vec4 color;
#ifdef YR_GRADIENT
    YR_GRADIENT_FIELDS
#endif
} material;

layout(location = 0) in vec4 color;
#ifdef YR_GRADIENT
layout(location = 1) in vec2 item;
#endif

layout(location = 0) out vec4 outColor;

void main() {
    vec4 k = color * material.color;
#ifdef YR_GRADIENT
    vec4 g;
    YR_GRADIENT_COLOR(material, item, g)
    outColor = vec4(k.rgb * g.rgb * k.a, k.a * g.a);
#else
    outColor = vec4(k.rgb * k.a, k.a);
#endif
}
