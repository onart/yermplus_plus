// 빌트인 lit 조각 셰이더의 main·출력 조각. 색 = Σ 빛 yrLitLight + yrLitAmbient + 방출, 알파 = 기본색 알파.
// 매크로(넣기 전에 정함): YR_LIT_TONEMAP(보기의 노출·곡선으로 톤 매핑), YR_LIT_ENCODE(선형 → sRGB),
//   YR_LIT_CUSTOM_LIGHTING(조명 조각 lit_lighting.glsl 을 넣지 않음 — 윗단이 yrLitLight·yrLitAmbient 를 정의),
//   YR_LIGHT_CLUSTERS(forward+ 판: 블록의 방향광 뒤 픽셀의 클러스터 목록을 돎, light_layout.glsl 머리),
//   YR_VISIBILITY_CUSTOM(가시성 조각 visibility_shadowmap.glsl 을 넣지 않음 — 윗단이 yrVisibility 를 정의),
//   YR_RAY_MASK(세트 1 마스크 판: 빛 번호로 읽는 visibility_raymask.glsl 의 yrRayMaskTaps·yrRayMaskVisibility 를 씀, yrVisibility 는 보지 않음.
//   YR_LIGHT_CLUSTERS 와 함께면 forward+ 마스크 판 — 클러스터 빛의 번호는 방향광 수 + 빛 배열 번호, YR_PROBE_GI 와 함께면 프로브 마스크 판),
//   YR_SCREEN_AO(세트 1 AO 판: 간접광 yrLitAmbient 에 픽셀의 화면 공간 가림을 곱함 — 직접광·방출에는 곱하지 않음, spec-09c RT4d).
//
// 조명만 바꾸기(예: 셀 셰이딩). 나머지(입력·출력, LitMaterial 의 값·텍스처·세트 2)는 그대로 씁니다:
//     #version 450
//     #include "lit_surface.glsl"
//     #define YR_LIT_CUSTOM_LIGHTING
//     vec3 yrLitLight(YrSurface s, vec3 l, vec3 radiance) { ... }
//     vec3 yrLitAmbient(YrSurface s) { ... }
//     #include "lit_main.glsl"
// 이렇게 구운 모듈을 LitMaterial::create 에 줍니다. LitOutput::TONEMAPPED 이면 YR_LIT_TONEMAP(+ UNORM 타깃용 YR_LIT_ENCODE)도 정해
// 빌트인과 같은 짝(lit_tonemap.frag·lit_tonemap_srgb.frag)으로 굽습니다. forward+ 판도 쓰려면 YR_LIGHT_CLUSTERS 를 정한 짝을 더 굽고
// (#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)) LitMaterial::create 의 clusterFragment·clusterSrgbFragment 로 줍니다.
#include "lit_surface.glsl"
#include "tonemap.glsl"
#ifndef YR_VISIBILITY_CUSTOM
#include "visibility_shadowmap.glsl"
#endif
#ifndef YR_LIT_CUSTOM_LIGHTING
#include "lit_lighting.glsl"
#endif

layout(location = 0) out vec4 outColor;

void main() {
    YrSurface s = yrLitSurface();
    vec3 color = vec3(0.0);
#ifdef YR_RAY_MASK
    YrRayMaskTaps rayMaskTaps = yrRayMaskTaps(gl_FragCoord.xy, s.world, normalize(inNormal));
#define YR_LIT_VISIBILITY(light, number) yrRayMaskVisibility(rayMaskTaps, number)
#else
#define YR_LIT_VISIBILITY(light, number) yrVisibility(light, s.world, s.normal)
#endif
#ifdef YR_LIGHT_CLUSTERS
    uint directional = yrDirectionalLightCount();
    for (uint i = 0u; i < directional; ++i) {
        vec3 l;
        vec3 radiance = yrLightIncoming(view.lights[i], s.world, l) * YR_LIT_VISIBILITY(view.lights[i], i);
        color += yrLitLight(s, l, radiance);
    }
    uint cluster = yrClusterIndex(s.world);
    uint count = yrClusterLightCount(cluster);
    for (uint j = 0u; j < count; ++j) {
        uint index;   // 빛 배열 번호(빛 번호 = 방향광 수 + 이것 — 마스크 판)
        YrLight light = yrClusterLight(cluster, j, index);
        vec3 l;
        vec3 radiance = yrLightIncoming(light, s.world, l) * YR_LIT_VISIBILITY(light, directional + index);
        color += yrLitLight(s, l, radiance);
    }
#else
    uint count = yrLightCount();
    for (uint i = 0u; i < count; ++i) {
        vec3 l;
        vec3 radiance = yrLightIncoming(view.lights[i], s.world, l) * YR_LIT_VISIBILITY(view.lights[i], i);
        color += yrLitLight(s, l, radiance);
    }
#endif
#ifdef YR_SCREEN_AO
    color += yrLitAmbient(s) * yrScreenAmbientOcclusion(gl_FragCoord.xy);
#else
    color += yrLitAmbient(s);
#endif
    color += s.emissive;

#ifdef YR_LIT_TONEMAP
    color = yrToneMap(color, view.toneMap.x, int(view.toneMap.y + 0.5));
#ifdef YR_LIT_ENCODE
    color = yrEncodeSrgb(color);
#endif
#endif
    outColor = vec4(color, s.alpha);
}
