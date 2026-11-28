// 빌트인 글자 조각 셰이더(비트맵): 페이지 값을 덮임 비율로 씁니다. 색 = 머티리얼 색 × 글자 색, 알파에 덮임을 곱함.
#include "glyph_layout.glsl"

void main() {
    vec4 c = material.color * color;
    float coverage = texture(sampler2D(pageTexture, pageSampler), uv).r;
    outColor = vec4(c.rgb, c.a * coverage);
#ifdef YR_MASK
    float mk;
    YR_MASK_VALUE(material, glyphTextures[1], glyphSampler, world, mk)
    outColor.a *= mk;   // 곱하지 않은 알파
#endif
}
