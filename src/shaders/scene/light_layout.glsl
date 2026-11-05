// 빛 받는 3D 셰이더의 공용 선언(빌트인 lit 만의 것이 아님). 세트 1 은 yr_scene.h 의 SceneViewData + SceneLightBlock, 세트 3 은
// SceneInstanceData 와 같은 꼴입니다(std140). 세트 0 은 쓰지 않고, 세트 2(머티리얼)는 셰이더마다 다릅니다(빌트인은 lit_material.glsl).
// 빛 하나가 표면 점에 주는 값은 yrLightIncoming 으로 읽습니다(빌트인 lit 과 같은 감쇠·원뿔).
#ifndef YR_LIGHT_LAYOUT_GLSL_
#define YR_LIGHT_LAYOUT_GLSL_
#include "yr_shader.glsl"

#define YR_LIGHT_MAX 32
#define YR_LIGHT_DIRECTIONAL 0
#define YR_LIGHT_POINT 1
#define YR_LIGHT_SPOT 2

struct YrLight {
    vec4 positionRange;     // 월드 위치, 범위
    vec4 directionType;     // 빛이 나아가는 월드 방향(정규화), 종류
    vec4 colorIntensity;    // 선형 RGB, 세기
    vec4 spot;              // cos(안쪽 각), cos(바깥 각), 0, 0
};

YR_DYNAMIC_UBO(1, 0, View) {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    vec4 cameraPosition;
    vec4 targetSize;
    vec4 toneMap;           // 노출, 곡선, 0, 0
    vec4 ambientSky;
    vec4 ambientGround;
    uvec4 counts;           // 빛 수, 0, 0, 0
    YrLight lights[YR_LIGHT_MAX];
} view;

YR_DYNAMIC_UBO(3, 0, Instance) {
    mat4 model;
    mat3 normal;
    vec4 user;
} instance;

// 보기의 빛 수(YR_LIGHT_MAX 로 자름).
uint yrLightCount() {
    return min(view.counts.x, uint(YR_LIGHT_MAX));
}

// 빛 하나가 월드 점 world 에 주는 들어오는 값(선형 RGB)과 점에서 빛 쪽 방향 l(정규화).
// 방향광 = 색 × 세기, 점광 = 색 × 세기 × 창(1 − (d / 범위)⁴)² / max(d², 0.0001),
// 스폿 = 점광 × 원뿔((cosθ − cos바깥) / max(cos안 − cos바깥, 0.0001) 을 0~1 로 자른 것의 제곱).
vec3 yrLightIncoming(YrLight light, vec3 world, out vec3 l) {
    int type = int(light.directionType.w + 0.5);
    vec3 radiance = light.colorIntensity.rgb * light.colorIntensity.w;
    if (type == YR_LIGHT_DIRECTIONAL) {
        l = -light.directionType.xyz;
        return radiance;
    }
    vec3 toLight = light.positionRange.xyz - world;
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
    return radiance;
}

// 월드 점 world 에서 카메라 쪽 방향(정규화). 직교 카메라는 카메라 +Z 의 반대입니다.
vec3 yrViewDirection(vec3 world) {
    if (view.proj[3][3] == 1.0) { return -normalize(vec3(view.view[0][2], view.view[1][2], view.view[2][2])); }
    return normalize(view.cameraPosition.xyz - world);
}

#endif
