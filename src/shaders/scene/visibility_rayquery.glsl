// 가시성 함수의 두 번째 구현: ray query(spec-09a RT2, Q7). 방향광은 빛 쪽으로 TLAS 에 광선 하나(맞으면 0, 아니면 1), 점·스폿은 그림자 맵
// (yrShadow) 그대로입니다. 넣는 셰이더는 YR_RAY_QUERY(세트 1 광선 판, light_layout.glsl)와 YR_VISIBILITY_CUSTOM 을 정하고
// GL_EXT_ray_query 를 켜고 #pragma yr_ray_query 를 적습니다(빌트인은 lit_rayquery.frag).
// 광선: 원점은 표면 점을 법선 쪽으로 YR_RAY_QUERY_NORMAL_OFFSET(월드 단위, 기본 0.01)만큼 민 곳, tMin 0, tMax 1e4, 인스턴스 마스크
// SCENE_RAY_MASK_OPAQUE(반투명은 가리지 않음 — spec-09d 축 6), 깃발은 첫 맞음에서 끝냄 +
// 불투명. 빛을 등진 면(N·L ≤ 0)은 조명 항이 0 이라 광선을 쏘지 않고 1 입니다.
#ifndef YR_VISIBILITY_RAYQUERY_GLSL_
#define YR_VISIBILITY_RAYQUERY_GLSL_
#include "light_layout.glsl"

#ifndef YR_RAY_QUERY_NORMAL_OFFSET
#define YR_RAY_QUERY_NORMAL_OFFSET 0.01
#endif

float yrVisibility(YrLight light, vec3 world, vec3 normal) {
    if (int(light.directionType.w + 0.5) != YR_LIGHT_DIRECTIONAL) { return yrShadow(light, world, normal); }
    vec3 l = -light.directionType.xyz;
    if (dot(normal, l) <= 0.0) { return 1.0; }
    rayQueryEXT q;
    rayQueryInitializeEXT(q, yr_tlas, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, 0x01,
                          world + normal * YR_RAY_QUERY_NORMAL_OFFSET, 0.0, l, 1.0e4);
    while (rayQueryProceedEXT(q)) {}
    return rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
}

#endif
