// 빌트인 lit 조각 셰이더 몸통. lit.frag(HDR)·lit_tonemap.frag(톤 매핑 + sRGB 인코딩)·lit_tonemap_srgb.frag(톤 매핑, 하드웨어 인코딩)가
// 매크로를 정하고 넣습니다: YR_LIT_TONEMAP(보기의 노출·곡선으로 톤 매핑), YR_LIT_ENCODE(선형 → sRGB).
//
// 셰이딩(선형 공간): PBR metallic-roughness. 확산은 Lambert(기본색 × (1 − F)(1 − 금속도) / π), 정반사는 Cook-Torrance
// D·G·F / (4 N·V N·L) 로 D = GGX(α = 거칠기²), G = Smith-Schlick(k = (거칠기 + 1)² / 8), F = Schlick(F0 = mix(0.04, 기본색, 금속도)).
// 빛 하나의 들어오는 값: 방향광 = 색 × 세기, 점광 = 색 × 세기 × 창(1 − (d / 범위)⁴)² / max(d², 0.0001),
// 스폿 = 점광 × 원뿔((cosθ − cos바깥) / max(cos안 − cos바깥, 0.0001) 을 0~1 로 자른 것의 제곱). 거칠기는 0.045 이상으로 씁니다.
// 환경광은 반구(법선 y 로 아래·위 색을 섞음) × 기본색, 그다음 방출을 더합니다. 직교 카메라는 시선 방향이 카메라 +Z 입니다.
#include "light_layout.glsl"
#include "tonemap.glsl"

layout(location = 0) in vec3 inWorld;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;

layout(location = 0) out vec4 outColor;

const float YR_PI = 3.14159265358979;

void main() {
    vec4 base = material.baseColor * texture(sampler2D(materialTextures[0], materialSampler), inUV);
    vec4 mr = texture(sampler2D(materialTextures[2], materialSampler), inUV);
    float metallic = clamp(material.params.x * mr.b, 0.0, 1.0);
    float roughness = clamp(material.params.y * mr.g, 0.045, 1.0);
    vec3 emissive = material.emissive.rgb * texture(sampler2D(materialTextures[3], materialSampler), inUV).rgb;

    // 법선: 접선 공간 법선 맵. 접선이 0 이면(정점에 접선이 없음) 기하 법선 그대로. 샘플은 분기 밖에서(미분이 균일해야 함, WGSL 검사).
    vec3 m = texture(sampler2D(materialTextures[1], materialSampler), inUV).xyz * 2.0 - 1.0;
    vec3 n = normalize(inNormal);
    vec3 t = inTangent.xyz;
    if (dot(t, t) > 1e-12) {
        t = normalize(t - n * dot(n, t));
        vec3 b = cross(n, t) * (inTangent.w < 0.0 ? -1.0 : 1.0);
        m.xy *= material.params.z;
        n = normalize(t * m.x + b * m.y + n * m.z);
    }

    vec3 v;
    if (view.proj[3][3] == 1.0) { v = -normalize(vec3(view.view[0][2], view.view[1][2], view.view[2][2])); }
    else { v = normalize(view.cameraPosition.xyz - inWorld); }
    float nv = max(dot(n, v), 1e-4);
    float a = roughness * roughness;
    float a2 = a * a;
    float k = (roughness + 1.0) * (roughness + 1.0) / 8.0;
    vec3 f0 = mix(vec3(0.04), base.rgb, metallic);

    vec3 color = vec3(0.0);
    uint count = min(view.counts.x, uint(YR_LIGHT_MAX));
    for (uint i = 0u; i < count; ++i) {
        YrLight light = view.lights[i];
        int type = int(light.directionType.w + 0.5);
        vec3 l;
        vec3 radiance = light.colorIntensity.rgb * light.colorIntensity.w;
        if (type == YR_LIGHT_DIRECTIONAL) {
            l = -light.directionType.xyz;
        }
        else {
            vec3 toLight = light.positionRange.xyz - inWorld;
            float d2 = dot(toLight, toLight);
            float d = sqrt(d2);
            l = toLight / max(d, 1e-6);
            float q = d / light.positionRange.w;
            float window = clamp(1.0 - q * q * q * q, 0.0, 1.0);
            radiance *= window * window / max(d2, 1e-4);
            if (type == YR_LIGHT_SPOT) {
                float cd = dot(-l, light.directionType.xyz);
                float s = clamp((cd - light.spot.y) / max(light.spot.x - light.spot.y, 1e-4), 0.0, 1.0);
                radiance *= s * s;
            }
        }
        float nl = dot(n, l);
        if (nl <= 0.0) { continue; }
        vec3 h = normalize(l + v);
        float nh = max(dot(n, h), 0.0);
        float vh = max(dot(v, h), 0.0);
        float dd = nh * nh * (a2 - 1.0) + 1.0;
        float D = a2 / (YR_PI * dd * dd);
        float G = (nv / (nv * (1.0 - k) + k)) * (nl / (nl * (1.0 - k) + k));
        vec3 F = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
        vec3 specular = D * G * F / (4.0 * nv * nl);
        vec3 diffuse = (1.0 - F) * (1.0 - metallic) * base.rgb / YR_PI;
        color += (diffuse + specular) * radiance * nl;
    }
    color += mix(view.ambientGround.rgb, view.ambientSky.rgb, n.y * 0.5 + 0.5) * base.rgb;
    color += emissive;

#ifdef YR_LIT_TONEMAP
    color = yrToneMap(color, view.toneMap.x, int(view.toneMap.y + 0.5));
#ifdef YR_LIT_ENCODE
    color = yrEncodeSrgb(color);
#endif
#endif
    outColor = vec4(color, base.a);
}
