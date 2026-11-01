#version 450
// 빌트인 unlit 정점 셰이더. 깊이 선행·불투명·반투명이 모두 이것을 씁니다(깊이 선행은 조각 셰이더 없이).
// 깊이 선행과 불투명이 같은 깊이를 내야 불투명의 EQUAL 비교가 맞으므로 gl_Position 을 invariant 로 둡니다.
#include "unlit_layout.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec2 inUV;

layout(location = 0) out vec2 outUV;

invariant gl_Position;

void main() {
    outUV = inUV;
    gl_Position = view.viewProj * (instance.model * vec4(inPosition, 1.0));
}
