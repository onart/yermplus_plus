// 빌트인 다각형 조각 셰이더(scene/yr_shape2d.h): 정점 색 × 머티리얼 색을 미리 곱한 알파로. 프린지의 알파는 정점에서 보간됩니다.
#include "yr_shader.glsl"
#if defined(YR_GRADIENT) || defined(YR_MASK)
#include "gradient.glsl"
#endif
#ifdef YR_MASK
#include "mask.glsl"
#endif

layout(set = 2, binding = 0, std140) uniform PolygonMaterial {
    vec4 color;
#if defined(YR_GRADIENT) || defined(YR_MASK)
    YR_GRADIENT_FIELDS   // 마스크 판은 그라디언트를 안 써도 칸을 둠(마스크 칸 자리 고정)
#endif
#ifdef YR_MASK
    YR_MASK_FIELDS
#endif
} material;
#ifdef YR_MASK
layout(set = 2, binding = 1) uniform texture2D maskTexture;
layout(set = 2, binding = 2) uniform sampler maskSampler;
#endif

layout(location = 0) in vec4 color;
#ifdef YR_GRADIENT
layout(location = 1) in vec2 item;
#endif
#ifdef YR_MASK
layout(location = 2) in vec2 world;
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
#ifdef YR_MASK
    float mk;
    YR_MASK_VALUE(material, maskTexture, maskSampler, world, mk)
    outColor *= mk;   // 미리 곱한 알파: 색 전체
#endif
}
