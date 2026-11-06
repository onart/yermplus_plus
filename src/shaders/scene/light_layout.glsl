// 빛 받는 3D 셰이더의 공용 선언(빌트인 lit 만의 것이 아님). 세트 1 은 yr_scene.h 의 SceneViewData + SceneLightBlock(블록, 바인딩 0)과
// 그림자 아틀라스(깊이 텍스처 1 + 비교 샘플러 2), 세트 3 은 SceneInstanceData 와 같은 꼴입니다(std140). 세트 0 은 쓰지 않고, 세트 2(머티리얼)는
// 셰이더마다 다릅니다(빌트인은 lit_material.glsl). 빛 하나가 표면 점에 주는 값은 yrLightIncoming, 그림자는 yrShadow 로 읽습니다.
// 아틀라스는 samplerShadow 로 선언하므로 쓰지 않는 단계에서도 WebGPU 종류가 깊이·비교로 맞습니다(셰이더 도구).
#ifndef YR_LIGHT_LAYOUT_GLSL_
#define YR_LIGHT_LAYOUT_GLSL_
#include "yr_shader.glsl"

#define YR_LIGHT_MAX 32
#define YR_SHADOW_MAX 8
#define YR_LIGHT_DIRECTIONAL 0
#define YR_LIGHT_POINT 1
#define YR_LIGHT_SPOT 2

struct YrLight {
    vec4 positionRange;     // 월드 위치, 범위
    vec4 directionType;     // 빛이 나아가는 월드 방향(정규화), 종류
    vec4 colorIntensity;    // 선형 RGB, 세기
    vec4 spot;              // cos(안쪽 각), cos(바깥 각), 첫 그림자 칸(-1 이면 없음), 칸 수
};

struct YrShadow {
    mat4 viewProj;          // 월드 → 그림자 클립(STANDARD, 역 Z)
    vec4 rect;              // 아틀라스 텍스처 좌표(x, y, 너비, 높이, 0 행이 위)
    vec4 params;            // 캐스케이드 끝(뷰 공간 깊이), 법선 오프셋, 섞기 폭, 0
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
    uvec4 counts;           // 빛 수, 그림자 칸 수, 0, 0
    YrLight lights[YR_LIGHT_MAX];
    YrShadow shadows[YR_SHADOW_MAX];
} view;
layout(set = 1, binding = 1) uniform texture2D shadowAtlas;
layout(set = 1, binding = 2) uniform samplerShadow shadowSampler;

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

// 그림자 칸 slot 에서 월드 점 world 가 빛을 받는 비율(0~1). 3×3 PCF(하드웨어 선형 비교, 칸 가장자리 1.5 텍셀 안으로 자름).
// 칸 밖(클립 xy 가 -1~1 밖, 깊이가 0~1 밖, w ≤ 0)이면 1. 비교는 받는 점 깊이 ≥ 저장 깊이(역 Z)면 빛.
float yrShadowSlot(int slot, vec3 world) {
    vec4 c = view.shadows[slot].viewProj * vec4(world, 1.0);
    if (c.w <= 0.0) { return 1.0; }
    vec3 ndc = c.xyz / c.w;
    if (abs(ndc.x) > 1.0 || abs(ndc.y) > 1.0 || ndc.z < 0.0 || ndc.z > 1.0) { return 1.0; }
    vec4 rect = view.shadows[slot].rect;
    vec2 uv = rect.xy + vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * rect.zw;
    vec2 texel = 1.0 / vec2(textureSize(sampler2DShadow(shadowAtlas, shadowSampler), 0));
    vec2 lo = rect.xy + texel * 1.5;
    vec2 hi = rect.xy + rect.zw - texel * 1.5;
    float sum = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 p = clamp(uv + vec2(float(x), float(y)) * texel, lo, hi);
            sum += textureLod(sampler2DShadow(shadowAtlas, shadowSampler), vec3(p, ndc.z), 0.0);
        }
    }
    return sum / 9.0;
}

// 빛 light 가 월드 점 world(법선 normal)에 닿는 비율(0~1). 그림자 칸이 없으면 1. 받는 점을 법선 쪽으로 법선 오프셋만큼 밀고,
// 캐스케이드가 여럿이면(방향광) 카메라 뷰 공간 깊이로 칸을 고르고 칸 끝 앞 섞기 폭 안에서는 다음 칸과 섞습니다. 마지막 칸 뒤는 1.
float yrShadow(YrLight light, vec3 world, vec3 normal) {
    if (light.spot.w < 0.5) { return 1.0; }
    int first = int(light.spot.z + 0.5);
    int count = int(light.spot.w + 0.5);
    vec3 p = world + normal * view.shadows[first].params.y;
    if (count == 1) { return yrShadowSlot(first, p); }
    float depth = (view.view * vec4(world, 1.0)).z;
    for (int i = 0; i < count; ++i) {
        vec4 params = view.shadows[first + i].params;
        if (depth >= params.x) { continue; }
        float s = yrShadowSlot(first + i, p);
        if (i + 1 < count && params.z > 0.0 && depth > params.x - params.z) {
            s = mix(s, yrShadowSlot(first + i + 1, p), (depth - (params.x - params.z)) / params.z);
        }
        return s;
    }
    return 1.0;
}

// 월드 점 world 에서 카메라 쪽 방향(정규화). 직교 카메라는 카메라 +Z 의 반대입니다.
vec3 yrViewDirection(vec3 world) {
    if (view.proj[3][3] == 1.0) { return -normalize(vec3(view.view[0][2], view.view[1][2], view.view[2][2])); }
    return normalize(view.cameraPosition.xyz - world);
}

#endif
