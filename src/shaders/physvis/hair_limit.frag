#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 움직임 제한의 도형(진단): 가두는 것은 머리끈 색, 미는 것은 회색.
#include "hair_view.glsl"

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec3 vToEye;
layout(location = 2) flat in uint vHead;
layout(location = 3) flat in uint vKeeps;
layout(location = 0) out vec4 outColor;

void main() {
    loadView(vHead);
    vec3 n = normalize(vNormal);
    if (dot(n, vToEye) < 0.0) { n = -n; }
    float light = view.light.w + (1.0 - view.light.w) * max(dot(n, view.light.xyz) * 0.75 + 0.25, 0.0);
    outColor = vec4(encode((vKeeps != 0u ? view.bandColor.xyz : vec3(0.55, 0.57, 0.62)) * light), 1.0);
}
