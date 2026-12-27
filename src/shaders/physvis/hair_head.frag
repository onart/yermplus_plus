#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 머리 바탕의 색: 두피 영역(HairGroom::scalpHeight 와 같은 식)은 머리색으로 칠해 가닥 사이가 비어 보이지 않게, 나머지는 피부색.
#include "hair_view.glsl"

layout(location = 0) in vec3 vDirection;
layout(location = 0) out vec4 outColor;

layout(location = 1) flat in uint vHead;

void main() {
    viewIndex = vHead;
    vec3 d = normalize(vDirection);
    vec3 n = normalize(d / view.headRadii.xyz);
    float r = length(d.xz);
    float t = ((r > 1e-6 ? d.z / r : 0.0) * 0.5 + 0.5) * 7.0;
    int i = min(int(t), 6);
    float line[8] = float[8](view.hairline0.x, view.hairline0.y, view.hairline0.z, view.hairline0.w, view.hairline1.x, view.hairline1.y, view.hairline1.z, view.hairline1.w);
    float height = d.y - mix(line[i], line[i + 1], t - float(i));
    vec3 c = mix(view.skinColor.xyz, view.hairColor.xyz * 0.55, smoothstep(-0.03, 0.02, height));
    float light = view.light.w + (1.0 - view.light.w) * max(dot(n, view.light.xyz) * 0.75 + 0.25, 0.0);
    outColor = vec4(encode(c * light), 1.0);
}
