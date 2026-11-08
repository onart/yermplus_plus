#version 450
// viewray·proxybox 블록(tests/gpu/block_viewray.cpp·block_proxybox.cpp)의 씬 항목 정점 셰이더. 세트 1·3 은 빌트인 꼴(light_layout.glsl).
#include "light_layout.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 0) out vec3 outWorld;

void main() {
    vec4 world = instance.model * vec4(inPosition, 1.0);
    outWorld = world.xyz;
    gl_Position = view.viewProj * world;
}
