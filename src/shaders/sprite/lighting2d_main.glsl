// 2D 조명 패스(Lighting2D, scene/yr_light2d.h 머리말 "조명")의 조각 셰이더 main. 정점 셰이더는 scene/deferred_lighting.vert
// (전체 화면 삼각형, 회전한 클립 xy 를 넘김)를 같이 씁니다.
// 세트 0 = Params(정적 UBO 0) · G 버퍼 텍스처 셋(1: 알베도, 법선·높이, 스페큘러) · 점 샘플러 2.
// 세트 1 = 빛: YR_LIGHT2D_TILES 면 저장 버퍼 하나(빛 16 단어씩 + 타일 표 + 목록), 아니면 UBO 빛 배열(LIGHT2D_UNIFORM_MAX).
#include "yr_shader.glsl"

#define YR_PI 3.14159265
#define YR_LIGHT2D_MAX 256

layout(set = 0, binding = 0, std140) uniform Params {
    vec4 clipToCamX;
    vec4 clipToCamY;
    vec4 camToWorldX;
    vec4 camToWorldY;
    vec4 view;        // 월드 → 카메라 2×2 (00, 01, 10, 11)
    vec4 gbuffer;     // 화면 원점 오프셋 x·y, G 버퍼 너비·높이
    vec4 ambient;
    uvec4 counts;     // 빛 수, 방향광 수, 타일 열 수, 타일 행 수
    uvec4 offsets;    // 타일 표 시작 단어, 목록 시작 단어, 타일 한 변, 그림자 배정 기록 시작 단어(HLc)
    vec4 worldToCam;  // 월드 → 카메라의 이동 xy, 0, 0
    vec4 shadow;      // 기준 판 표본 수, 걸음(텍셀), 0, 0 (HLb)
} params;
layout(set = 0, binding = 1) uniform texture2D gbufferTextures[3];
layout(set = 0, binding = 2) uniform sampler gbufferSampler;

struct YrLight2D {
    vec4 positionRange;   // 자리 x·y, 높이, 범위
    vec4 directionType;   // 나아가는 방향(3D), 종류
    vec4 colorIntensity;
    vec4 spot;            // cos(안쪽), cos(바깥), 그림자, 0
};

#ifdef YR_LIGHT2D_TILES
layout(set = 1, binding = 0, std430) readonly buffer Lights2D {
    uint words[];
} lights2d;

YrLight2D yrLight2D(uint i) {
    uint b = i * 16u;
    YrLight2D l;
    l.positionRange = uintBitsToFloat(uvec4(lights2d.words[b], lights2d.words[b + 1u], lights2d.words[b + 2u], lights2d.words[b + 3u]));
    l.directionType = uintBitsToFloat(uvec4(lights2d.words[b + 4u], lights2d.words[b + 5u], lights2d.words[b + 6u], lights2d.words[b + 7u]));
    l.colorIntensity = uintBitsToFloat(uvec4(lights2d.words[b + 8u], lights2d.words[b + 9u], lights2d.words[b + 10u], lights2d.words[b + 11u]));
    l.spot = uintBitsToFloat(uvec4(lights2d.words[b + 12u], lights2d.words[b + 13u], lights2d.words[b + 14u], lights2d.words[b + 15u]));
    return l;
}
#else
layout(set = 1, binding = 0, std140) uniform Lights2D {
    YrLight2D lights[YR_LIGHT2D_MAX];
} lights2d;

YrLight2D yrLight2D(uint i) {
    return lights2d.lights[i];
}
#endif

#if defined(YR_SHADOW_REFERENCE) || defined(YR_SHADOW_MAXMIP)
#include "shadow2d_reference.glsl"
#endif
#ifdef YR_SHADOW_MAXMIP
#include "shadow2d_maxmip.glsl"
#endif
#ifdef YR_SHADOW_HORIZON
#include "shadow2d_horizon.glsl"
#endif

layout(location = 0) in vec2 inClip;
layout(location = 0) out vec4 outColor;

float yrHeightAt(ivec2 p, ivec2 size) {
    p = clamp(p, ivec2(0), size - 1);
    return texelFetch(sampler2D(gbufferTextures[1], gbufferSampler), p, 0).z;
}

// 빛 하나(머리말 "조명"): 확산 (1 − F) × 알베도 + π × GGX 정반사, 들어온 값 × N·L.
vec3 yrShade2D(YrLight2D light, vec3 world, vec3 n, vec3 albedo, float roughness, float f0) {
    int type = int(light.directionType.w + 0.5);
    vec3 radiance = light.colorIntensity.rgb * light.colorIntensity.w;
    vec3 l;
    if (type == 0) {
        l = -light.directionType.xyz;
    }
    else {
        vec3 toLight = vec3(light.positionRange.xy - world.xy, light.positionRange.z - world.z);
        float dxy = length(toLight.xy);
        if (dxy >= light.positionRange.w) { return vec3(0.0); }
        float q = dxy / light.positionRange.w;
        float q2 = q * q;
        float window = clamp(1.0 - q2 * q2, 0.0, 1.0);
        radiance *= window * window;
        if (type == 2) {
            float cd = dxy > 1e-4 ? dot(-toLight.xy / dxy, light.directionType.xy) : 1.0;
            float s = clamp((cd - light.spot.y) / max(light.spot.x - light.spot.y, 1e-4), 0.0, 1.0);
            radiance *= s * s;
        }
        l = toLight / max(length(toLight), 1e-6);
    }
    float nl = dot(n, l);
    if (nl <= 0.0) { return vec3(0.0); }
    vec3 v = vec3(0.0, 0.0, 1.0);
    float nv = max(n.z, 1e-4);
    float r = max(roughness, 0.04);
    float a = r * r;
    float a2 = a * a;
    float k = (r + 1.0) * (r + 1.0) / 8.0;
    vec3 h = normalize(l + v);
    float nh = max(dot(n, h), 0.0);
    float vh = max(dot(v, h), 0.0);
    float dd = nh * nh * (a2 - 1.0) + 1.0;
    float D = a2 / (YR_PI * dd * dd);
    float G = (nv / (nv * (1.0 - k) + k)) * (nl / (nl * (1.0 - k) + k));
    float F = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    float specular = D * G * F / (4.0 * nv * nl);
    return ((1.0 - F) * albedo + vec3(YR_PI * specular)) * radiance * nl;
}

// 빛 하나 + 그림자(그 빛이 무엇이라도 주고 그림자를 드리울 때만 셈).
// i = 빛 번호(주 경로의 배정 기록).
vec3 yrLightContribution2D(uint i, YrLight2D light, vec3 p, vec3 n, vec3 albedo, float roughness, float f0, ivec2 size) {
    vec3 c = yrShade2D(light, p, n, albedo, roughness, f0);
#ifdef YR_SHADOW_REFERENCE
    if (light.spot.z > 0.5 && (c.r > 0.0 || c.g > 0.0 || c.b > 0.0)) { c *= yrShadowReference(light, p, size); }
#endif
#ifdef YR_SHADOW_HORIZON
    if (light.spot.z > 0.5 && (c.r > 0.0 || c.g > 0.0 || c.b > 0.0)) { c *= yrShadowHorizon(i, light, p); }
#endif
#ifdef YR_SHADOW_MAXMIP
    if (light.spot.z > 0.5 && (c.r > 0.0 || c.g > 0.0 || c.b > 0.0)) { c *= yrShadowMaxMip(light, p, size); }
#endif
    return c;
}

void main() {
    vec3 clip = vec3(inClip, 1.0);
    vec2 cam = vec2(dot(params.clipToCamX.xyz, clip), dot(params.clipToCamY.xyz, clip));
    vec3 camH = vec3(cam, 1.0);
    vec2 world = vec2(dot(params.camToWorldX.xyz, camH), dot(params.camToWorldY.xyz, camH));
    ivec2 size = ivec2(params.gbuffer.zw);
    ivec2 g = clamp(ivec2(floor(cam + params.gbuffer.xy)), ivec2(0), size - 1);

    vec4 albedo = texelFetch(sampler2D(gbufferTextures[0], gbufferSampler), g, 0);
    if (albedo.a < 0.5) {   // 빛 받는 것이 없음: 지운 값(배경) 그대로
        outColor = albedo;
        return;
    }
    vec4 nh = texelFetch(sampler2D(gbufferTextures[1], gbufferSampler), g, 0);
    vec2 spec = texelFetch(sampler2D(gbufferTextures[2], gbufferSampler), g, 0).rg;
    vec3 n;
    if (nh.w > 0.5) {
        vec2 xy = nh.xy;
        n = vec3(xy, sqrt(max(1.0 - dot(xy, xy), 0.0)));
    }
    else {
        // 높이 기울기(G 버퍼 픽셀) → 월드: dH/dworld = Vᵀ · dH/dpixel.
        float dx = (yrHeightAt(g + ivec2(1, 0), size) - yrHeightAt(g - ivec2(1, 0), size)) * 0.5;
        float dy = (yrHeightAt(g + ivec2(0, 1), size) - yrHeightAt(g - ivec2(0, 1), size)) * 0.5;
        vec2 gw = vec2(params.view.x * dx + params.view.z * dy, params.view.y * dx + params.view.w * dy);
        n = normalize(vec3(-gw, 1.0));
    }
    vec3 p = vec3(world, nh.z);
    vec3 color = albedo.rgb * params.ambient.rgb;
    uint directional = params.counts.y;
    for (uint i = 0u; i < directional; ++i) {
        color += yrLightContribution2D(i, yrLight2D(i), p, n, albedo.rgb, spec.r, spec.g, size);
    }
#ifdef YR_LIGHT2D_TILES
    uvec2 t = min(uvec2(max(cam, vec2(0.0))) / params.offsets.z, params.counts.zw - 1u);
    uint tile = t.y * params.counts.z + t.x;
    uint start = lights2d.words[params.offsets.x + tile * 2u];
    uint count = lights2d.words[params.offsets.x + tile * 2u + 1u];
    for (uint j = 0u; j < count; ++j) {
        uint i = lights2d.words[params.offsets.y + start + j];
        color += yrLightContribution2D(i, yrLight2D(i), p, n, albedo.rgb, spec.r, spec.g, size);
    }
#else
    for (uint i = directional; i < params.counts.x; ++i) {
        color += yrLightContribution2D(i, yrLight2D(i), p, n, albedo.rgb, spec.r, spec.g, size);
    }
#endif
    outColor = vec4(color, 1.0);
}
