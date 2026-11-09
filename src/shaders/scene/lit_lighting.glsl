// 빌트인 lit 의 조명 조각(선형 공간): PBR metallic-roughness. lit_main.glsl 이 YR_LIT_CUSTOM_LIGHTING 이 없을 때 넣습니다.
// 확산은 Lambert(기본색 × (1 − F)(1 − 금속도) / π), 정반사는 Cook-Torrance D·G·F / (4 N·V N·L) 로
// D = GGX(α = 거칠기²), G = Smith-Schlick(k = (거칠기 + 1)² / 8), F = Schlick(F0 = mix(0.04, 기본색, 금속도)).
// 환경광은 반구(법선 y 로 아래·위 색을 섞음) × 기본색입니다.

// 빛 하나: 점에서 빛 쪽 방향 l, 들어오는 값 radiance(yrLightIncoming). 뒤에서 오면 0.
vec3 yrLitLight(YrSurface s, vec3 l, vec3 radiance) {
    vec3 n = s.normal;
    vec3 v = s.view;
    float nl = dot(n, l);
    if (nl <= 0.0) { return vec3(0.0); }
    float nv = max(dot(n, v), 1e-4);
    float a = s.roughness * s.roughness;
    float a2 = a * a;
    float k = (s.roughness + 1.0) * (s.roughness + 1.0) / 8.0;
    vec3 f0 = mix(vec3(0.04), s.baseColor, s.metallic);
    vec3 h = normalize(l + v);
    float nh = max(dot(n, h), 0.0);
    float vh = max(dot(v, h), 0.0);
    float dd = nh * nh * (a2 - 1.0) + 1.0;
    float D = a2 / (YR_PI * dd * dd);
    float G = (nv / (nv * (1.0 - k) + k)) * (nl / (nl * (1.0 - k) + k));
    vec3 F = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    vec3 specular = D * G * F / (4.0 * nv * nl);
    vec3 diffuse = (1.0 - F) * (1.0 - s.metallic) * s.baseColor / YR_PI;
    return (diffuse + specular) * radiance * nl;
}

// 환경광. 프로브 판(YR_PROBE_GI, spec-09b Q7)은 반구 대신 프로브 irradiance E: 확산 = 기본색 × E / π(프로브가 반구 환경광 L 만 받으면
// E = πL 이라 반구 판과 같은 값).
#ifdef YR_PROBE_GI
#include "probe_sample.glsl"
vec3 yrLitAmbient(YrSurface s) {
    return yrProbeIrradiance(gl_FragCoord.xy, s.world, s.normal) * s.baseColor / YR_PI;
}
#else
vec3 yrLitAmbient(YrSurface s) {
    return mix(view.ambientGround.rgb, view.ambientSky.rgb, s.normal.y * 0.5 + 0.5) * s.baseColor;
}
#endif
