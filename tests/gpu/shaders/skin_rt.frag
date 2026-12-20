#version 460
#extension GL_EXT_ray_query : require
#pragma yr_ray_query
// skin 블록 판 skin_rt(spec-58 AN4): 픽셀의 NDC (x, y) 에서 -z 로 광선 하나 — refit 한 BLAS(스키닝 출력)에 맞으면 흰색, 아니면 버림.
// 맨 윗줄(단어 덤프)은 건드리지 않습니다. push x, y = 너비·높이.
layout(set = 0, binding = 0) uniform accelerationStructureEXT yr_tlas;
layout(push_constant) uniform Push { uvec4 a; } pc;
layout(location = 0) out vec4 outColor;
void main() {
    if (gl_FragCoord.y < 1.0) { discard; }
    vec2 ndc = vec2(gl_FragCoord.x / float(pc.a.x) * 2.0 - 1.0, 1.0 - gl_FragCoord.y / float(pc.a.y) * 2.0);
    rayQueryEXT q;
    rayQueryInitializeEXT(q, yr_tlas, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, 0xFF, vec3(ndc, 1.0), 0.0, vec3(0.0, 0.0, -1.0), 2.0);
    while (rayQueryProceedEXT(q)) {}
    if (rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT) { discard; }
    outColor = vec4(1.0);
}
