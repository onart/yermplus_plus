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
    if (view.toon.x > 0.5) {
        float v = dot(normalize(vNormal), view.light.xyz) * 0.5 + 0.5, soft = max(view.toon.y, 1e-4);
        light = mix(0.6, 1.0, smoothstep(view.toonShadow.w - soft, view.toonShadow.w + soft, v));
    }
    outColor = vec4(encode(view.bandColor.xyz * light), 1.0);
}
