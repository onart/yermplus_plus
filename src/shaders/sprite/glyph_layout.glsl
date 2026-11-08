// 빌트인 글자 조각 셰이더(glyph_bitmap.frag·glyph_sdf.frag)의 세트 2. 페이지 텍스처는 어느 포맷이든 .r 을 읽습니다(yr_font.h).
#include "yr_shader.glsl"

layout(set = 2, binding = 0, std140) uniform GlyphMaterial {
    vec4 color;
    vec4 params;   // x: SDF 경계 값(0~1, FontStrike::sdfOnEdge)
} material;
layout(set = 2, binding = 1) uniform texture2D pageTexture;
layout(set = 2, binding = 2) uniform sampler pageSampler;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 color;

layout(location = 0) out vec4 outColor;
