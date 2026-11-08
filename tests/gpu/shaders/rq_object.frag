#version 460
#extension GL_EXT_ray_query : require
#pragma yr_ray_query
// rayquery 블록(spec-09a RT2): 방향광 쪽으로 그림자 광선 하나(TLAS). R = 보임(0/1), G = N·L, B = 물체 번호.
layout(set = 0, binding = 0) uniform Light {
    vec4 toLight;   // xyz = 빛 쪽 단위 방향
    vec4 params;    // x = 원점 밀기, y = tMin, z = tMax
} u;
layout(set = 0, binding = 1) uniform accelerationStructureEXT yr_tlas;
layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vNormal;
layout(location = 2) flat in vec4 vColor;
layout(location = 0) out vec4 outColor;
void main() {
    vec3 n = normalize(vNormal);
    vec3 L = u.toLight.xyz;
    float ndl = max(dot(n, L), 0.0);
    float vis = 1.0;
    if(ndl > 0.0) {
        rayQueryEXT q;
        rayQueryInitializeEXT(q, yr_tlas, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, 0xFF, vWorld + n * u.params.x, u.params.y, L, u.params.z);
        while(rayQueryProceedEXT(q)) {}
        vis = rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
    }
    outColor = vec4(vis, ndl, vColor.x, 1.0);
}
