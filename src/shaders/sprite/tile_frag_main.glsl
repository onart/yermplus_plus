// 빌트인 타일맵 조각 셰이더: 텍스처 × 머티리얼 색(sprite.frag 와 같은 식, 세트 2 블록만 타일 것).
#include "tile_material.glsl"
#ifdef YR_LIT
#include "lit2d.glsl"
#endif

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 color;
#ifdef YR_MASK
layout(location = 2) in vec2 world;
#endif
#ifdef YR_LIT
layout(location = 2) in vec4 frame;
#else
layout(location = 0) out vec4 outColor;
#endif

void main() {
    vec4 tint = material.color * color;   // 곱하지 않은 알파
#ifdef YR_PMA
    tint.rgb *= tint.a;   // 텍스처가 미리 곱한 알파
#endif
    outColor = texture(sampler2D(colorTexture, colorSampler), uv) * tint;
#ifdef YR_MASK
    float mk;
    YR_MASK_VALUE(material, tileTextures[1], tileSampler, world, mk)
#ifdef YR_PMA
    outColor *= mk;     // 미리 곱한 알파: 색 전체
#else
    outColor.a *= mk;   // 곱하지 않은 알파
#endif
#endif
#ifdef YR_LIT
    vec3 nt = texture(sampler2D(tileTextures[1], tileSampler), uv).rgb;
    float ht = texture(sampler2D(tileTextures[2], tileSampler), uv).r;
    vec2 st = texture(sampler2D(tileTextures[3], tileSampler), uv).rg;
    bool hasNormal = material.litHeight.w > 0.5;
    float h = material.litHeight.x + (material.litHeight.z > 0.5 ? ht * material.litHeight.y : 0.0);
    yrLit2DWrite(outColor, false, hasNormal ? yrLit2DNormal(nt, frame) : vec3(0.0, 0.0, 1.0), hasNormal, h, st * material.litSpecular.xy);
#endif
}
