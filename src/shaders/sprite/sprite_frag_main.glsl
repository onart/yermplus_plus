// 빌트인 스프라이트 조각 셰이더: 텍스처 × 머티리얼 색 × 스프라이트 색.
#include "yr_shader.glsl"
#ifdef YR_MASK
#include "mask.glsl"
#endif

layout(set = 2, binding = 0, std140) uniform SpriteMaterial {
    vec4 color;
#ifdef YR_MASK
    YR_MASK_FIELDS
#endif
} material;
#ifdef YR_MASK
layout(set = 2, binding = 1) uniform texture2D spriteTextures[2];   // 색, 마스크(타입당 바인딩 하나 — 배열)
layout(set = 2, binding = 2) uniform sampler spriteSampler;          // 둘이 나눔(GL 은 샘플러 배열을 결합 샘플러로 못 옮김 — yr_mask2d.h "샘플러")
#define colorTexture spriteTextures[0]
#define colorSampler spriteSampler
#else
layout(set = 2, binding = 1) uniform texture2D colorTexture;
layout(set = 2, binding = 2) uniform sampler colorSampler;
#endif

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 color;
#ifdef YR_MASK
layout(location = 2) in vec2 world;
#endif

layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(sampler2D(colorTexture, colorSampler), uv) * material.color * color;
#ifdef YR_MASK
    float mk;
    YR_MASK_VALUE(material, spriteTextures[1], spriteSampler, world, mk)
    outColor.a *= mk;   // 곱하지 않은 알파
#endif
}
