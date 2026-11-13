// 광선 그림자 마스크 패스 본문(ray_shadow_mask.comp·ray_shadow_mask_cluster.comp, yr_ray_shadow_mask.h 머리말 "실행"). 넣기 전에 판(.comp)이
// #version·GL_EXT_ray_query·#pragma yr_ray_query 와 YR_RAY_MASK_COMPUTE·YR_LIGHT_NO_INSTANCE(클러스터 판은 YR_LIGHT_CLUSTERS 도)를 정합니다.
// 세기 판(_count.comp)은 YR_RAY_MASK_COUNT 도 정해 텍셀마다 쏜 광선 수를 누적 카운터에 더합니다(spec-09d RTD-c).
// 단어는 먼저 모든 구획을 1 로 쓰고 가린 빛의 비트만 지웁니다(텍셀마다 스레드 하나라 읽고 고쳐 써도 됨).
#ifndef YR_RAY_SHADOW_MASK_MAIN_GLSL_
#define YR_RAY_SHADOW_MASK_MAIN_GLSL_
#include "light_layout.glsl"
#include "gbuffer.glsl"

// 시작점 밀기(월드, RT2 visibility_rayquery.glsl 과 같은 값)
#define YR_RAY_MASK_NORMAL_OFFSET 0.01
// 점·스폿 광선 끝을 빛 앞에서 멈추는 여유(월드)
#define YR_RAY_MASK_LIGHT_MARGIN 0.01
// 방향광 광선 길이
#define YR_RAY_MASK_DIRECTIONAL_LENGTH 1.0e4
// SCENE_RAY_MASK_OPAQUE(yr_scene.h)
#define YR_RAY_MASK_OPAQUE 0x01

layout(local_size_x = 8, local_size_y = 8) in;

#ifdef YR_RAY_MASK_COUNT
// 세기 판(_count.comp): 세트 0 저장 버퍼 배열 = [마스크 단어, 광선 카운터(words[0] 누적, 2³² 에서 돎)]
layout(set = 0, binding = 0, std430) buffer MaskStorage { uint words[]; } maskStorage[2];
#define maskOut maskStorage[0]
#else
layout(set = 0, binding = 0, std430) buffer MaskWords { uint words[]; } maskOut;
#endif
layout(set = 0, binding = 1, rgba16f) writeonly uniform image2D guideOut;
layout(set = 2, binding = 0, std140) uniform RayShadowMaskParams {
    uvec4 mask;             // 마스크 너비, 높이, 배율, 구획 수
    uvec4 source;           // 입력 너비, 높이, 구획 하나의 단어 수, 입력 법선 부호화(0 팔면체·1 G 버퍼)
    uvec4 lights;           // 빛 수, 0, 0, 0
} params;
layout(set = 2, binding = 1, std430) readonly buffer RayShadowBits { uint bits[]; } casting;   // 빛 번호마다 광선 그림자 표시
layout(set = 2, binding = 2) uniform texture2D sources[2];   // 깊이, 법선
layout(set = 2, binding = 3) uniform sampler pointSampler;

void main() {
    uvec2 t = gl_GlobalInvocationID.xy;
    uvec2 size = params.mask.xy;
    if (t.x >= size.x || t.y >= size.y) { return; }
    uint scale = params.mask.z, layers = params.mask.w, plane = params.source.z;
    uint texel = t.y * size.x + t.x;
    uvec2 p = min(t * scale + uvec2(scale / 2u), params.source.xy - 1u);
    float z = texelFetch(sampler2D(sources[0], pointSampler), ivec2(p), 0).r;
    if (z <= 0.0) {   // 먼 면(역 Z): 그린 것 없음
        for (uint l = 0u; l < layers; ++l) { maskOut.words[l * plane + texel] = 0xFFFFFFFFu; }
        imageStore(guideOut, ivec2(t), vec4(0.0));
        return;
    }
    vec4 k = view.pixelToNdc;
    vec2 fc = vec2(p) + 0.5;
    vec4 h = view.invViewProj * vec4(fc.x * k.x - 1.0, fc.y * k.y - sign(k.y), z * k.z + (1.0 - k.z), 1.0);
    vec3 world = h.xyz / h.w;
    vec4 e = texelFetch(sampler2D(sources[1], pointSampler), ivec2(p), 0);
    vec3 n;
    if (params.source.w == 0u) {   // 팔면체 [-1, 1]²(lit_depth_normal.frag)
        n = vec3(e.xy, 1.0 - abs(e.x) - abs(e.y));
        if (n.z < 0.0) { n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0); }
        n = normalize(n);
    }
    else {
        n = yrGBufferDecodeNormal(e.rgb);
    }
    vec2 o = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
    if (n.z < 0.0) { o = (1.0 - abs(o.yx)) * vec2(o.x >= 0.0 ? 1.0 : -1.0, o.y >= 0.0 ? 1.0 : -1.0); }
    imageStore(guideOut, ivec2(t), vec4((view.view * vec4(world, 1.0)).z, o, 0.0));

    vec3 origin = world + n * YR_RAY_MASK_NORMAL_OFFSET;
    for (uint l = 0u; l < layers; ++l) { maskOut.words[l * plane + texel] = 0xFFFFFFFFu; }
#ifdef YR_LIGHT_CLUSTERS
    // 클러스터 판: 블록 앞 방향광 D 개 뒤 이 점의 클러스터 목록만(빛 번호 = D + 빛 배열 번호). 목록에 없는 빛은 이 점에 닿지 않아 비트 1.
    uint directional = yrDirectionalLightCount();
    uint cluster = yrClusterIndex(world);
    uint total = directional + yrClusterLightCount(cluster);
#else
    uint total = min(params.lights.x, yrLightCount());
#endif
#ifdef YR_RAY_MASK_COUNT
    uint rays = 0u;   // 이 텍셀이 쏜 광선(끝에 카운터로)
#endif
    for (uint k = 0u; k < total; ++k) {
        YrLight light;
        uint b;
#ifdef YR_LIGHT_CLUSTERS
        if (k < directional) {
            light = view.lights[k];
            b = k;
        }
        else {
            light = yrClusterLight(cluster, k - directional, b);
            b += directional;
        }
        if (b >= params.lights.x) { continue; }
#else
        light = view.lights[k];
        b = k;
#endif
        if (((casting.bits[b >> 5u] >> (b & 31u)) & 1u) == 0u) { continue; }
        vec3 c = light.colorIntensity.rgb * light.colorIntensity.w;
        if (max(c.r, max(c.g, c.b)) <= 0.0) { continue; }
        int type = int(light.directionType.w + 0.5);
        vec3 dir;
        float tMax;
        if (type == YR_LIGHT_DIRECTIONAL) {
            dir = -light.directionType.xyz;
            tMax = YR_RAY_MASK_DIRECTIONAL_LENGTH;
        }
        else {
            vec3 toLight = light.positionRange.xyz - world;
            float d = length(toLight);
            if (d >= light.positionRange.w || d <= 0.0) { continue; }   // 범위 밖(창 0)
            dir = toLight / d;
            if (type == YR_LIGHT_SPOT && dot(-dir, light.directionType.xyz) <= light.spot.y) { continue; }   // 원뿔 밖
            tMax = distance(light.positionRange.xyz, origin) - YR_RAY_MASK_LIGHT_MARGIN;
            if (tMax <= 0.0) { continue; }
        }
        if (dot(n, dir) <= 0.0) { continue; }   // 빛을 등짐
#ifdef YR_RAY_MASK_COUNT
        ++rays;
#endif
        rayQueryEXT q;
        rayQueryInitializeEXT(q, yr_tlas, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, YR_RAY_MASK_OPAQUE, origin, 0.0, dir, tMax);
        while (rayQueryProceedEXT(q)) {}
        if (rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
            uint w = (b >> 5u) * plane + texel;
            maskOut.words[w] &= ~(1u << (b & 31u));
        }
    }
#ifdef YR_RAY_MASK_COUNT
    if (rays != 0u) { atomicAdd(maskStorage[1].words[0], rays); }
#endif
}

#endif
