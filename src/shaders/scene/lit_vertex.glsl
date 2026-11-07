// 빌트인 lit 정점 셰이더 본문(lit.vert·lit_cluster.vert 가 넣음). 두 판이 같은 식이라 깊이 선행(lit.vert)과 forward+ 판 불투명의
// EQUAL 비교가 맞습니다.
// 깊이 선행·불투명·반투명이 모두 이것을 씁니다(깊이 선행은 조각 셰이더 없이, forward+ 판은 불투명·반투명만).
// 깊이 선행과 불투명이 같은 깊이를 내야 불투명의 EQUAL 비교가 맞으므로 gl_Position 을 invariant 로 둡니다.
#include "light_layout.glsl"
#include "lit_material.glsl"   // 깊이 선행은 이 셰이더뿐이라 세트 2 도 여기서 선언(레이아웃이 조각 셰이더 있는 종류와 같게)

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;    // xyz 지역 접선, w 종법선 부호(±1)

layout(location = 0) out vec3 outWorld;
layout(location = 1) out vec3 outNormal;
layout(location = 2) out vec2 outUV;
layout(location = 3) out vec4 outTangent;

invariant gl_Position;

void main() {
    vec4 world = instance.model * vec4(inPosition, 1.0);
    outWorld = world.xyz;
    outNormal = instance.normal * inNormal;
    outTangent = vec4(mat3(instance.model) * inTangent.xyz, inTangent.w);
    outUV = inUV;
    gl_Position = view.viewProj * world;
}
