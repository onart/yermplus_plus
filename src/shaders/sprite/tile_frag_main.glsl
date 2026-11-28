// 빌트인 타일맵 조각 셰이더: 텍스처 × 머티리얼 색(sprite.frag 와 같은 식, 세트 2 블록만 타일 것).
#include "tile_material.glsl"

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
    YR_MASK_VALUE(material, tileTextures[1], tileSampler, world, mk)
    outColor.a *= mk;   // 곱하지 않은 알파
#endif
}
