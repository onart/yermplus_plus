// 톤 매핑 곡선과 sRGB 인코딩(ToneMapper·셰이더 끝 톤 매핑 lit 이 같이 씀). 곡선 번호는 yr_scene.h 의 ToneMapCurve 와 같습니다.
#ifndef YR_TONEMAP_GLSL_
#define YR_TONEMAP_GLSL_

// 노출을 곱한 선형 HDR → 0~1. 0 ACES 근사(Narkowicz 2015), 1 Reinhard, 2 자르기만.
vec3 yrToneMap(vec3 c, float exposure, int curve) {
    vec3 x = max(c * exposure, vec3(0.0));
    if (curve == 0) {
        x = (x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14);
    }
    else if (curve == 1) {
        x = x / (1.0 + x);
    }
    return clamp(x, 0.0, 1.0);
}

// 선형 → sRGB(구간식, IEC 61966-2-1).
vec3 yrEncodeSrgb(vec3 c) {
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;
    return mix(hi, lo, lessThanEqual(c, vec3(0.0031308)));
}

#endif
