// 빌트인 스프라이트 조각 셰이더: 텍스처 × 머티리얼 색 × 스프라이트 색.
#include "yr_shader.glsl"
#if defined(YR_MASK) || defined(YR_LIT)
#include "mask.glsl"
#endif
#ifdef YR_LIT
#include "lit2d.glsl"
#endif

layout(set = 2, binding = 0, std140) uniform SpriteMaterial {
    vec4 color;
#if defined(YR_MASK) || defined(YR_LIT)
    YR_MASK_FIELDS   // LIT 판은 마스크를 안 써도 칸을 둠(LIT 칸 자리 고정)
#endif
#ifdef YR_LIT
    YR_LIT2D_FIELDS
#endif
} material;
#ifdef YR_LIT
layout(set = 2, binding = 1) uniform texture2D spriteTextures[4];   // 색, 법선, 높이, 스페큘러(타입당 바인딩 하나 — 배열)
layout(set = 2, binding = 2) uniform sampler spriteSampler;          // 넷이 나눔
#define colorTexture spriteTextures[0]
#define colorSampler spriteSampler
#elif defined(YR_MASK)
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
    YR_MASK_VALUE(material, spriteTextures[1], spriteSampler, world, mk)
#ifdef YR_PMA
    outColor *= mk;     // 미리 곱한 알파: 색 전체
#else
    outColor.a *= mk;   // 곱하지 않은 알파
#endif
#endif
#ifdef YR_LIT
    vec3 nt = texture(sampler2D(spriteTextures[1], spriteSampler), uv).rgb;
    float ht = texture(sampler2D(spriteTextures[2], spriteSampler), uv).r;
    vec2 st = texture(sampler2D(spriteTextures[3], spriteSampler), uv).rg;
    bool hasNormal = material.litHeight.w > 0.5;
    float h = material.litHeight.x + (material.litHeight.z > 0.5 ? ht * material.litHeight.y : 0.0);
    yrLit2DWrite(outColor, false, hasNormal ? yrLit2DNormal(nt, frame) : vec3(0.0, 0.0, 1.0), hasNormal, h, st * material.litSpecular.xy);
#endif
}
