#version 450
// proxybox 블록의 래스터 항목: instance.user.rgb 색 그대로.
#include "light_layout.glsl"

layout(location = 0) in vec3 inWorld;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = vec4(instance.user.rgb, 1.0);
}
