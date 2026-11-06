// 빌트인 lit 조각 셰이더의 main·출력 조각. 색 = Σ 빛 yrLitLight + yrLitAmbient + 방출, 알파 = 기본색 알파.
// 매크로(넣기 전에 정함): YR_LIT_TONEMAP(보기의 노출·곡선으로 톤 매핑), YR_LIT_ENCODE(선형 → sRGB),
//   YR_LIT_CUSTOM_LIGHTING(조명 조각 lit_lighting.glsl 을 넣지 않음 — 윗단이 yrLitLight·yrLitAmbient 를 정의).
//
// 조명만 바꾸기(예: 셀 셰이딩). 나머지(입력·출력, LitMaterial 의 값·텍스처·세트 2)는 그대로 씁니다:
//     #version 450
//     #include "lit_surface.glsl"
//     #define YR_LIT_CUSTOM_LIGHTING
//     vec3 yrLitLight(YrSurface s, vec3 l, vec3 radiance) { ... }
//     vec3 yrLitAmbient(YrSurface s) { ... }
//     #include "lit_main.glsl"
// 이렇게 구운 모듈을 LitMaterial::create 에 줍니다. LitOutput::TONEMAPPED 이면 YR_LIT_TONEMAP(+ UNORM 타깃용 YR_LIT_ENCODE)도 정해
// 빌트인과 같은 짝(lit_tonemap.frag·lit_tonemap_srgb.frag)으로 굽습니다.
#include "lit_surface.glsl"
#include "tonemap.glsl"
#ifndef YR_LIT_CUSTOM_LIGHTING
#include "lit_lighting.glsl"
#endif

layout(location = 0) out vec4 outColor;

void main() {
    YrSurface s = yrLitSurface();
    vec3 color = vec3(0.0);
    uint count = yrLightCount();
    for (uint i = 0u; i < count; ++i) {
        vec3 l;
        vec3 radiance = yrLightIncoming(view.lights[i], s.world, l) * yrShadow(view.lights[i], s.world, s.normal);
        color += yrLitLight(s, l, radiance);
    }
    color += yrLitAmbient(s);
    color += s.emissive;

#ifdef YR_LIT_TONEMAP
    color = yrToneMap(color, view.toneMap.x, int(view.toneMap.y + 0.5));
#ifdef YR_LIT_ENCODE
    color = yrEncodeSrgb(color);
#endif
#endif
    outColor = vec4(color, s.alpha);
}
