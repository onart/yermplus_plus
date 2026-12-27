#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 머리끈의 색.
#include "hair_view.glsl"

layout(location = 0) in vec3 vNormal;
layout(location = 0) out vec4 outColor;

layout(location = 1) flat in uint vHead;

void main() {
    viewIndex = vHead;
    float light = view.light.w + (1.0 - view.light.w) * max(dot(normalize(vNormal), view.light.xyz) * 0.75 + 0.25, 0.0);
    outColor = vec4(encode(view.bandColor.xyz * light), 1.0);
}
