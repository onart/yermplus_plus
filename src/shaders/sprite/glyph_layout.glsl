// 빌트인 글자 조각 셰이더(glyph_bitmap.frag·glyph_sdf.frag)의 세트 2. 페이지 텍스처는 어느 포맷이든 .r 을 읽습니다(yr_font.h).
#include "yr_shader.glsl"
#ifdef YR_MASK
#include "mask.glsl"
#endif

layout(set = 2, binding = 0, std140) uniform GlyphMaterial {
    vec4 color;
    vec4 params;   // x: SDF 경계 값(0~1, FontStrike::sdfOnEdge)
#ifdef YR_MASK
    YR_MASK_FIELDS
#endif
} material;
#ifdef YR_MASK
layout(set = 2, binding = 1) uniform texture2D glyphTextures[2];   // 페이지, 마스크(타입당 바인딩 하나 — 배열)
layout(set = 2, binding = 2) uniform sampler glyphSampler;          // 둘이 나눔(GL 은 샘플러 배열을 결합 샘플러로 못 옮김 — yr_mask2d.h "샘플러")
#define pageTexture glyphTextures[0]
#define pageSampler glyphSampler
#else
layout(set = 2, binding = 1) uniform texture2D pageTexture;
layout(set = 2, binding = 2) uniform sampler pageSampler;
#endif

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 color;
#ifdef YR_MASK
layout(location = 2) in vec2 world;
#endif

layout(location = 0) out vec4 outColor;
