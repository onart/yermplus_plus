// 빌트인 lit 의 표면 꼴 YrSurface 와 상수(lit_surface.glsl·조명 패스 deferred_lighting_main.glsl 이 같이 씀). 조명 조각(lit_lighting.glsl)이 이것을 받습니다.
#ifndef YR_LIT_TYPES_GLSL_
#define YR_LIT_TYPES_GLSL_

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

#endif
