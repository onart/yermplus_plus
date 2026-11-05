// 빌트인 lit 조각 셰이더의 입력 조각: 정점 출력(lit.vert)과 머티리얼(lit_material.glsl)을 읽어 표면 YrSurface 를 만듭니다.
// 조명 조각을 바꾸는 셰이더는 이것을 먼저 넣고 YrSurface 를 받는 함수를 정의합니다(lit_main.glsl 머리).
#ifndef YR_LIT_SURFACE_GLSL_
#define YR_LIT_SURFACE_GLSL_
#include "light_layout.glsl"
#include "lit_material.glsl"

layout(location = 0) in vec3 inWorld;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;

const float YR_PI = 3.14159265358979;

struct YrSurface {
    vec3 world;         // 월드 위치
    vec3 normal;        // 월드 법선(법선 맵 적용, 정규화)
    vec3 view;          // 카메라 쪽 방향(정규화)
    vec2 uv;
    vec3 baseColor;     // 선형, 기본색 × 텍스처
    float alpha;
    float metallic;     // 0~1, 값 × 텍스처 B
    float roughness;    // 0.045~1, 값 × 텍스처 G
    vec3 emissive;      // 선형, 값 × 텍스처
};

YrSurface yrLitSurface() {
    YrSurface s;
    vec4 base = material.baseColor * texture(sampler2D(materialTextures[0], materialSampler), inUV);
    vec4 mr = texture(sampler2D(materialTextures[2], materialSampler), inUV);
    s.baseColor = base.rgb;
    s.alpha = base.a;
    s.metallic = clamp(material.params.x * mr.b, 0.0, 1.0);
    s.roughness = clamp(material.params.y * mr.g, 0.045, 1.0);
    s.emissive = material.emissive.rgb * texture(sampler2D(materialTextures[3], materialSampler), inUV).rgb;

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
    s.normal = n;
    s.world = inWorld;
    s.view = yrViewDirection(inWorld);
    s.uv = inUV;
    return s;
}

#endif
