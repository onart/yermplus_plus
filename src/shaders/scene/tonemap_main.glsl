// 톤 매핑 패스(ToneMapper) 조각 셰이더의 main 조각. 매크로(넣기 전에 정함): YR_TONEMAP_ENCODE(선형 → sRGB, UNORM 타깃),
// YR_TONEMAP_CUSTOM_CURVE(빌트인 곡선을 넣지 않음 — 윗단이 yrToneMapCurve 를 정의).
//
// 곡선만 바꾸기:
//     #version 450
//     #include "tonemap.glsl"
//     #define YR_TONEMAP_CUSTOM_CURVE
//     vec3 yrToneMapCurve(vec3 hdr, float exposure, int curve) { ... }   // 0~1 을 냄. curve 는 ToneMapper::setCurve 의 번호
//     #include "tonemap_main.glsl"
// YR_TONEMAP_ENCODE 를 정한 것과 정하지 않은 것 둘을 구워 ToneMapper::create 에 줍니다.
#include "tonemap.glsl"

layout(push_constant) uniform Push {
    vec4 params;
} push;
layout(set = 0, binding = 0) uniform texture2D source;
layout(set = 0, binding = 1) uniform sampler sourceSampler;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

#ifndef YR_TONEMAP_CUSTOM_CURVE
vec3 yrToneMapCurve(vec3 hdr, float exposure, int curve) {
    return yrToneMap(hdr, exposure, curve);
}
#endif

void main() {
    vec3 c = yrToneMapCurve(texture(sampler2D(source, sourceSampler), inUV).rgb, push.params.z, int(push.params.w + 0.5));
#ifdef YR_TONEMAP_ENCODE
    c = yrEncodeSrgb(c);
#endif
    outColor = vec4(c, 1.0);
}
