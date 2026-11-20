// 빛 받는 3D 셰이더의 공용 선언(빌트인 lit 만의 것이 아님). 세트 1 은 yr_scene.h 의 SceneViewData + SceneLightBlock(블록, 바인딩 0)과
// 그림자 아틀라스(깊이 텍스처 1 + 비교 샘플러 2), 세트 3 은 SceneInstanceData 와 같은 꼴입니다(std140). 세트 0 은 쓰지 않고, 세트 2(머티리얼)는
// 셰이더마다 다릅니다(빌트인은 lit_material.glsl). 빛 하나가 표면 점에 주는 값은 yrLightIncoming, 그림자는 yrShadow 로 읽습니다.
// 아틀라스는 samplerShadow 로 선언하므로 쓰지 않는 단계에서도 WebGPU 종류가 깊이·비교로 맞습니다(셰이더 도구).
// forward+: 넣기 전에 YR_LIGHT_CLUSTERS 를 정하면 세트 1 이 클러스터 판입니다(yr_scene.h 머리말 "forward+": 동적 UBO 0 + 클러스터 칸
// 동적 저장 버퍼 1 + 아틀라스 2 + 비교 샘플러 3, 칸 꼴은 yr_cluster.h). 그 판은 저장 버퍼가 있는 백엔드에만 굽습니다(#pragma yr_backends).
// 같은 세트를 쓰는 단계는 모두 같은 판이어야 합니다(정점 셰이더 포함). 광선 판: 넣기 전에 YR_RAY_QUERY 를 정하면 세트 1 끝에 TLAS(바인딩 3)가
// 붙습니다(spec-09a RT2, Vulkan·D3D12 만 — #pragma yr_ray_query). 마스크 판: 넣기 전에 YR_RAY_MASK 를 정하면 세트 1 이 광선 그림자 마스크 판입니다
// (spec-09d RTD, yr_scene.h 머리말 "마스크": 정적 UBO 마스크 값 0 · 보기 1 · 마스크 단어 2 · 아틀라스 3 · 안내 4 · 비교 5 · 점 6, 읽기는
// visibility_raymask.glsl). 광선 판과는 함께 쓰지 않고, 클러스터(forward+ 마스크 판)·프로브(프로브 마스크 판)와는 함께 씁니다(바인딩은
// 아래 "판별 바인딩" 표, spec-09d RTD-b). 빛은 블록 앞 방향광(yrDirectionalLightCount)을 돈 뒤
// 픽셀의 클러스터(yrClusterIndex) 목록(yrClusterLightCount·yrClusterLight)을 돕니다(lit_main.glsl).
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
    vec4 spot;              // cos(안쪽 각), cos(바깥 각), 첫 그림자 칸(-1 이면 없음), 칸 수 + 8 × (접촉 채널 + 1)(채널 없으면 칸 수 — yr_scene.h "접촉")
};

struct YrShadow {
    mat4 viewProj;          // 월드 → 그림자 클립(STANDARD, 역 Z)
    vec4 rect;              // 아틀라스 텍스처 좌표(x, y, 너비, 높이, 0 행이 위)
    vec4 params;            // 캐스케이드 끝(뷰 공간 깊이), 법선 오프셋, 섞기 폭, 0
};

// 프로브 판(spec-09b RT3a, YR_PROBE_GI): 세트 1 이 probe_layout.glsl 꼴(정적 UBO 0 · 보기 1 · 기록 2 · 텍스처 3~5 · 샘플러 6·7)이라
// 보기 UBO 가 바인딩 1 이고 그림자 아틀라스·비교 샘플러는 probe_layout.glsl 이 선언합니다. 클러스터·광선 판과 함께 쓰지 않습니다.
// 프로브 컴퓨트 판(spec-09b RT3b, YR_PROBE_COMPUTE — ProbeGI 의 컴퓨트 셰이더만): YR_PROBE_GI 와 같되 세트 1 이 ProbeParams 0 · 보기 1 ·
// 클립맵 2 · 선형 샘플러 3 이고(probe_layout.glsl) 그림자 아틀라스가 없어 yrShadow·yrShadowSlot 을 빼냅니다.
#ifdef YR_PROBE_COMPUTE
#ifndef YR_PROBE_GI
#define YR_PROBE_GI
#endif
#ifndef YR_LIGHT_NO_INSTANCE
#define YR_LIGHT_NO_INSTANCE
#endif
#endif
// 세트 1 판별 바인딩(타입 순서로 촘촘히: 정적 UBO, 동적 UBO, 정적 저장 버퍼, 동적 저장 버퍼, 텍스처, 샘플러, 가속 구조).
//   보통         보기 0 · 아틀라스 1 · 비교 2
//   클러스터     보기 0 · 클러스터 1 · 아틀라스 2 · 비교 3
//   광선         보통 + TLAS 3
//   프로브       ProbeParams 0 · 보기 1 · 기록 2 · 아틀라스 3 · irradiance 4 · 클립맵 5 · 비교 6 · 선형 7(probe_layout.glsl)
//   마스크       마스크 값 0 · 보기 1 · 단어 2 · 아틀라스 3 · 안내 4 · 비교 5 · 점 6
//   마스크+클러스터  마스크 값 0 · 보기 1 · 단어 2 · 클러스터 3 · 아틀라스 4 · 안내 5 · 비교 6 · 점 7(spec-09d RTD-b forward+)
//   프로브+마스크    ProbeParams + 마스크 값 0(한 블록) · 보기 1 · [기록, 단어] 2 · 아틀라스 3 · irradiance 4 · 클립맵 5 · 안내 6 · 비교 7 · 선형 8 · 점 9
//                    (세트마다 정적 UBO·정적 저장 버퍼가 하나 — probe_layout.glsl)
//   마스크 컴퓨트    보기 0 · TLAS 1 / 클러스터면 보기 0 · 클러스터 1 · TLAS 2(RayShadowMask 의 마스크 패스)
//   화면 공간    보기 0 · 아틀라스 1 · [가림] · [반사] · [접촉] · 비교 · 점(YR_SCREEN_AO·YR_SCREEN_SSR·YR_SCREEN_CONTACT, spec-09c RT4d·RT4e·RT4f —
//                View3D::screenSpaceViewSet): 켠 텍스처가 2 부터 이 순서로 촘촘히, 비교·점은 그 뒤. 예: AO 판 가림 2 · 비교 3 · 점 4 /
//                AO+SSR 판 가림 2 · 반사 3 · 비교 4 · 점 5 / 접촉 판 접촉 2 · 비교 3 · 점 4 / 셋 다 가림 2 · 반사 3 · 접촉 4 · 비교 5 · 점 6
//   프로브+화면 공간  ProbeParams 0 · 보기 1 · 기록 2 · 아틀라스 3 · irradiance 4 · 클립맵 5 · [가림] · [반사] · [접촉] · 비교 · 선형 · 점:
//                켠 텍스처가 6 부터 같은 순서로. 예: AO 가림 6 · 비교 7 · 선형 8 · 점 9 / 셋 다 가림 6 · 반사 7 · 접촉 8 · 비교 9 · 선형 10 · 점 11
//                화면 공간 판은 클러스터·광선·마스크 판과 함께 쓰지 않습니다.
#if (defined(YR_SCREEN_AO) || defined(YR_SCREEN_SSR) || defined(YR_SCREEN_CONTACT)) && (defined(YR_LIGHT_CLUSTERS) || defined(YR_RAY_QUERY) || defined(YR_RAY_MASK) || defined(YR_PROBE_COMPUTE))
#error YR_SCREEN_AO, YR_SCREEN_SSR or YR_SCREEN_CONTACT with YR_LIGHT_CLUSTERS, YR_RAY_QUERY, YR_RAY_MASK or YR_PROBE_COMPUTE
#endif
// 화면 공간 텍스처 수(가림·반사·접촉) — 비교 샘플러부터 그만큼 밀림(probe_layout.glsl 도 씀)
#ifdef YR_SCREEN_AO
#define YR_SCREEN_AO_COUNT 1
#else
#define YR_SCREEN_AO_COUNT 0
#endif
#ifdef YR_SCREEN_SSR
#define YR_SCREEN_SSR_COUNT 1
#else
#define YR_SCREEN_SSR_COUNT 0
#endif
#ifdef YR_SCREEN_CONTACT
#define YR_SCREEN_CONTACT_COUNT 1
#else
#define YR_SCREEN_CONTACT_COUNT 0
#endif
#define YR_SCREEN_TEXTURES (YR_SCREEN_AO_COUNT + YR_SCREEN_SSR_COUNT + YR_SCREEN_CONTACT_COUNT)
#if defined(YR_SCREEN_AO) || defined(YR_SCREEN_SSR) || defined(YR_SCREEN_CONTACT)
#define YR_SCREEN_ANY
#endif
#ifdef YR_PROBE_GI
#if defined(YR_LIGHT_CLUSTERS) || defined(YR_RAY_QUERY)
#error YR_PROBE_GI with YR_LIGHT_CLUSTERS or YR_RAY_QUERY
#endif
#define YR_VIEW_BINDING 1
#ifdef YR_RAY_MASK
#define YR_RAY_MASK_GUIDE_BINDING 6
#define YR_RAY_MASK_POINT_BINDING 9
#endif
#define YR_SCREEN_AO_BINDING 6
#define YR_SCREEN_SSR_BINDING (6 + YR_SCREEN_AO_COUNT)
#define YR_SCREEN_CONTACT_BINDING (6 + YR_SCREEN_AO_COUNT + YR_SCREEN_SSR_COUNT)
#define YR_SCREEN_SAMPLER_BINDING (8 + YR_SCREEN_TEXTURES)
#elif defined(YR_RAY_MASK)
#ifdef YR_RAY_QUERY
#error YR_RAY_MASK with YR_RAY_QUERY
#endif
#define YR_VIEW_BINDING 1
#define YR_RAY_MASK_PARAMS_BINDING 0
#define YR_RAY_MASK_WORDS_BINDING 2
#ifdef YR_LIGHT_CLUSTERS
#define YR_CLUSTER_BINDING 3
#define YR_ATLAS_BINDING 4
#define YR_RAY_MASK_GUIDE_BINDING 5
#define YR_SHADOW_SAMPLER_BINDING 6
#define YR_RAY_MASK_POINT_BINDING 7
#else
#define YR_ATLAS_BINDING 3
#define YR_RAY_MASK_GUIDE_BINDING 4
#define YR_SHADOW_SAMPLER_BINDING 5
#define YR_RAY_MASK_POINT_BINDING 6
#endif
#elif defined(YR_RAY_MASK_COMPUTE)
// 마스크 컴퓨트 판(RayShadowMask 의 마스크 패스만, ray_shadow_mask*.comp): 그림자 아틀라스가 없어 yrShadow·yrShadowSlot 을 빼냅니다. 넣는
// 셰이더는 GL_EXT_ray_query 를 켜고 #pragma yr_ray_query 를 적습니다.
#ifdef YR_RAY_QUERY
#error YR_RAY_MASK_COMPUTE with YR_RAY_QUERY
#endif
#define YR_VIEW_BINDING 0
#ifdef YR_LIGHT_CLUSTERS
#define YR_CLUSTER_BINDING 1
#define YR_TLAS_BINDING 2
#else
#define YR_TLAS_BINDING 1
#endif
#elif defined(YR_LIGHT_CLUSTERS)
#define YR_VIEW_BINDING 0
#define YR_CLUSTER_BINDING 1
#define YR_ATLAS_BINDING 2
#define YR_SHADOW_SAMPLER_BINDING 3
#elif defined(YR_SCREEN_ANY)
#define YR_VIEW_BINDING 0
#define YR_ATLAS_BINDING 1
#define YR_SCREEN_AO_BINDING 2
#define YR_SCREEN_SSR_BINDING (2 + YR_SCREEN_AO_COUNT)
#define YR_SCREEN_CONTACT_BINDING (2 + YR_SCREEN_AO_COUNT + YR_SCREEN_SSR_COUNT)
#define YR_SHADOW_SAMPLER_BINDING (2 + YR_SCREEN_TEXTURES)
#define YR_SCREEN_SAMPLER_BINDING (3 + YR_SCREEN_TEXTURES)
#else
#define YR_VIEW_BINDING 0
#define YR_ATLAS_BINDING 1
#define YR_SHADOW_SAMPLER_BINDING 2
#endif

YR_DYNAMIC_UBO(1, YR_VIEW_BINDING, View) {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    vec4 cameraPosition;
    vec4 targetSize;
    vec4 toneMap;           // 노출, 곡선, 0, 0
    mat4 invViewProj;       // 클립 → 월드(광선 기법 칸, view_ray.glsl)
    mat4 prevViewProj;      // 지난 보기 갱신의 viewProj
    vec4 pixelToNdc;        // 픽셀·저장 깊이 → NDC(yr_scene.h SceneViewData::pixelToNdc)
    vec4 jitter;            // 이번 xy·지난 zw 투영 지터(물리 픽셀, yr_scene.h SceneViewData::jitter)
    vec4 ambientSky;
    vec4 ambientGround;
    uvec4 counts;           // 빛 수, 그림자 칸 수, 앞의 방향광 수, 0
    YrLight lights[YR_LIGHT_MAX];
    YrShadow shadows[YR_SHADOW_MAX];
} view;
#ifdef YR_PROBE_GI
#include "probe_layout.glsl"
#endif
#ifdef YR_RAY_MASK
// 마스크 판(yr_ray_shadow_mask.h 머리말 "읽는 계약"). 값은 RayShadowMask 가 프레임마다 씁니다. 단어는 YR_RAY_MASK_WORD(i) 로 읽습니다.
#ifdef YR_PROBE_GI
#define rayMaskParams probeParams
#define YR_RAY_MASK_WORD(i) probeMaskStorage[1].words[i]
#else
#define YR_RAY_MASK_WORD(i) rayMaskWords.words[i]
layout(set = 1, binding = YR_RAY_MASK_PARAMS_BINDING, std140) uniform RayShadowMaskParams {
    uvec4 mask;             // 마스크 너비, 높이, 배율(1·2·4), 구획 수(빛 32 개마다 하나)
    uvec4 source;           // 입력 너비, 높이, 구획 하나의 단어 수(마스크 너비 × 높이), 입력 법선 부호화(0 팔면체·1 G 버퍼)
    uvec4 lights;           // 빛 수(빛 번호 범위), 0, 0, 0
} rayMaskParams;
// 단어 = words[구획 × 단어 수 + y × 마스크 너비 + x], 빛 번호 b 는 구획 b / 32 의 비트 b % 32(1 = 빛이 닿음).
layout(set = 1, binding = YR_RAY_MASK_WORDS_BINDING, std430) readonly buffer RayShadowMaskWords {
    uint words[];
} rayMaskWords;
#endif
// 안내(마스크 텍셀마다 대표 픽셀): x = 뷰 공간 깊이(> 0, 먼 면 0), yz = 법선 팔면체 [-1, 1]², w = 0.
layout(set = 1, binding = YR_RAY_MASK_GUIDE_BINDING) uniform texture2D rayMaskGuide;
layout(set = 1, binding = YR_RAY_MASK_POINT_BINDING) uniform sampler rayMaskSampler;
#endif
#ifdef YR_LIGHT_CLUSTERS
// 클러스터 칸(SceneClusterHeader + words): 빛 배열(빛마다 YrLight 16 단어)·클러스터 표((목록 안 시작, 개수))·번호 목록.
readonly YR_DYNAMIC_SSBO(1, YR_CLUSTER_BINDING, Clusters) {
    uvec4 grid;             // 열·행·조각 수, 빛 수
    vec4 scale;             // 타일 배율 x·y, 조각 식 기울기·치우침
    vec4 rowX;              // 뷰 → 클립(STANDARD, 회전 전)의 x·y·w 행
    vec4 rowY;
    vec4 rowW;
    uvec4 offsets;          // words 안 시작: 빛 배열, 클러스터 표, 번호 목록, 단어 수
    uint words[];
} clusters;
#endif
#ifdef YR_ATLAS_BINDING
layout(set = 1, binding = YR_ATLAS_BINDING) uniform texture2D shadowAtlas;
layout(set = 1, binding = YR_SHADOW_SAMPLER_BINDING) uniform samplerShadow shadowSampler;
#endif
#ifdef YR_SCREEN_AO
// AO 판(yr_ambient_occlusion.h 머리말 "읽는 계약"): AmbientOcclusion::output()(전체 해상도 R8, 0 = 다 가림·1 = 열림)을 점 샘플러로
// 픽셀 그대로 읽습니다. 좌표는 gl_FragCoord 행(텍스처 메모리 행 — 백엔드마다 같음, RT4d-a 함정). 간접광(yrLitAmbient)에만 곱합니다.
layout(set = 1, binding = YR_SCREEN_AO_BINDING) uniform texture2D screenAmbientOcclusion;
#endif
#ifdef YR_SCREEN_SSR
// SSR 판(yr_screen_reflection.h 머리말, spec-09c RT4e): ScreenSpaceReflection::output()(전체 해상도 RGBA16F, rgb = 믿음을 곱한 반사색, a = 믿음)을
// 점 샘플러로 픽셀 그대로 읽습니다(AO 와 같은 좌표).
layout(set = 1, binding = YR_SCREEN_SSR_BINDING) uniform texture2D screenReflection;
#endif
#ifdef YR_SCREEN_CONTACT
// 접촉 판(yr_contact_shadow.h 머리말 "읽는 계약", spec-09c RT4f): ContactShadow::output()(전체 해상도 RGBA8, 채널마다 빛 하나의 가시성 0~1)을
// 점 샘플러로 픽셀 그대로 읽습니다(AO 와 같은 좌표). 빛의 채널은 spot.w 윗비트(yrScreenContactShadow).
layout(set = 1, binding = YR_SCREEN_CONTACT_BINDING) uniform texture2D screenContact;
#endif
#ifdef YR_SCREEN_ANY
layout(set = 1, binding = YR_SCREEN_SAMPLER_BINDING) uniform sampler screenPointSampler;
#endif
#ifdef YR_SCREEN_AO
float yrScreenAmbientOcclusion(vec2 fragCoord) {
    return texelFetch(sampler2D(screenAmbientOcclusion, screenPointSampler), ivec2(fragCoord), 0).r;
}
#endif
#ifdef YR_SCREEN_SSR
vec4 yrScreenReflection(vec2 fragCoord) {
    return texelFetch(sampler2D(screenReflection, screenPointSampler), ivec2(fragCoord), 0);
}
#endif
#ifdef YR_SCREEN_CONTACT
// 빛 light 의 접촉 가시성(채널이 없으면 1).
float yrScreenContactShadow(vec2 fragCoord, YrLight light) {
    int channel = (int(light.spot.w + 0.5) >> 3) - 1;
    if (channel < 0) { return 1.0; }
    vec4 v = texelFetch(sampler2D(screenContact, screenPointSampler), ivec2(fragCoord), 0);
    return channel == 0 ? v.r : channel == 1 ? v.g : channel == 2 ? v.b : v.a;
}
#endif
#ifdef YR_TLAS_BINDING
layout(set = 1, binding = YR_TLAS_BINDING) uniform accelerationStructureEXT yr_tlas;
#endif
#ifdef YR_RAY_QUERY
#ifdef YR_LIGHT_CLUSTERS
// 광선 판은 보통 판 + TLAS 라 클러스터 판과 함께 쓰지 않습니다(spec-09a Q7·Q8). 아래 문구는 전처리기가 토큰으로 읽으므로 숫자를 넣지 않음
#error YR_RAY_QUERY and YR_LIGHT_CLUSTERS together
#endif
// 세트 1 광선 판(yr_scene.h 머리말 "광선"): 보통 판 뒤 TLAS 하나(바인딩 3). 넣는 셰이더는 GL_EXT_ray_query 를 켜고 #pragma yr_ray_query 를
// 적습니다(같은 세트를 쓰는 단계는 모두 — 정점 셰이더 포함).
layout(set = 1, binding = 3) uniform accelerationStructureEXT yr_tlas;
#endif

#ifndef YR_LIGHT_NO_INSTANCE   // 물체 없이 그리는 셰이더(조명 패스)는 정해서 세트 3 을 빼냄
YR_DYNAMIC_UBO(3, 0, Instance) {
    mat4 model;
    mat3 normal;
    vec4 user;
    vec4 prevModel[3];      // 지난 model 3×4 행 우선(yr_scene.h SceneInstanceData::prevModel)
} instance;
#endif

// 보기의 빛 수(YR_LIGHT_MAX 로 자름).
uint yrLightCount() {
    return min(view.counts.x, uint(YR_LIGHT_MAX));
}

// 블록 앞의 방향광 수(view.lights[0 .. 이것)). forward+ 판은 블록에서 이것만 돕니다.
uint yrDirectionalLightCount() {
    return min(view.counts.z, yrLightCount());
}

#ifdef YR_LIGHT_CLUSTERS
// 월드 점의 클러스터 번호(LightClusterBuilder::clusterIndex 와 같은 식, yr_cluster.h 머리말 "좌표").
uint yrClusterIndex(vec3 world) {
    vec4 v = view.view * vec4(world, 1.0);
    float w = dot(clusters.rowW, v);
    vec2 ndc = vec2(dot(clusters.rowX, v), dot(clusters.rowY, v)) / w;
    vec3 f = floor(vec3((ndc * 0.5 + 0.5) * clusters.scale.xy, log(max(v.z, 1.175494e-38)) * clusters.scale.z + clusters.scale.w));
    uvec3 c = uvec3(min(max(f, vec3(0.0)), vec3(clusters.grid.xyz - uvec3(1u))));
    return (c.z * clusters.grid.y + c.y) * clusters.grid.x + c.x;
}

// 클러스터의 빛 수.
uint yrClusterLightCount(uint cluster) {
    return clusters.words[clusters.offsets.y + cluster * 2u + 1u];
}

// 클러스터 목록의 j 번째 빛(빛 배열 순서 = 보기의 빛 고르기 점수 순서)과 그 빛 배열 번호 i. 그림자 칸 번호는 블록의 것(yrShadow 로 그대로
// 읽음). 빛 번호(마스크 판, spec-09d RTD-b)는 yrDirectionalLightCount() + i 입니다.
YrLight yrClusterLight(uint cluster, uint j, out uint i) {
    i = clusters.words[clusters.offsets.z + clusters.words[clusters.offsets.y + cluster * 2u] + j];
    uint o = clusters.offsets.x + i * 16u;
    YrLight l;
    l.positionRange = uintBitsToFloat(uvec4(clusters.words[o], clusters.words[o + 1u], clusters.words[o + 2u], clusters.words[o + 3u]));
    l.directionType = uintBitsToFloat(uvec4(clusters.words[o + 4u], clusters.words[o + 5u], clusters.words[o + 6u], clusters.words[o + 7u]));
    l.colorIntensity = uintBitsToFloat(uvec4(clusters.words[o + 8u], clusters.words[o + 9u], clusters.words[o + 10u], clusters.words[o + 11u]));
    l.spot = uintBitsToFloat(uvec4(clusters.words[o + 12u], clusters.words[o + 13u], clusters.words[o + 14u], clusters.words[o + 15u]));
    return l;
}

// 클러스터 목록의 j 번째 빛(번호가 필요 없을 때).
YrLight yrClusterLight(uint cluster, uint j) {
    uint i;
    return yrClusterLight(cluster, j, i);
}
#endif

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

#if !defined(YR_PROBE_COMPUTE) && !defined(YR_RAY_MASK_COMPUTE)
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
    int count = int(light.spot.w + 0.5) & 7;   // 윗비트는 접촉 채널
    if (count == 0) { return 1.0; }
    int first = int(light.spot.z + 0.5);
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
#endif

// 월드 점 world 에서 카메라 쪽 방향(정규화). 직교 카메라는 카메라 +Z 의 반대입니다.
vec3 yrViewDirection(vec3 world) {
    if (view.proj[3][3] == 1.0) { return -normalize(vec3(view.view[0][2], view.view[1][2], view.view[2][2])); }
    return normalize(view.cameraPosition.xyz - world);
}

#endif
