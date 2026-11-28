// 빌트인 글자 조각 셰이더(SDF): 경계 값에서 화면 픽셀 하나 폭으로 부드럽게 넘깁니다(fwidth). 확대·축소 어느 쪽이든 경계 폭이 1 픽셀입니다.
#include "glyph_layout.glsl"

void main() {
    vec4 c = material.color * color;
    float d = texture(sampler2D(pageTexture, pageSampler), uv).r;
    float w = max(fwidth(d), 1e-5);
    float coverage = clamp((d - material.params.x) / w + 0.5, 0.0, 1.0);
    outColor = vec4(c.rgb, c.a * coverage);
#ifdef YR_MASK
    float mk;
    YR_MASK_VALUE(material, glyphTextures[1], glyphSampler, world, mk)
    outColor.a *= mk;   // 곱하지 않은 알파
#endif
}
