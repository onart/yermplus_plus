#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 머리 바탕의 색: 두피 영역(HairGroom::scalpHeight 와 같은 식)은 머리색으로 칠해 가닥 사이가 비어 보이지 않게, 나머지는 피부색(두피만 칠하는 머리는 hair_scalp.frag).
#include "hair_view.glsl"

layout(location = 0) in vec3 vDirection;
layout(location = 0) out vec4 outColor;

layout(location = 1) flat in uint vHead;
layout(location = 2) in vec3 vNormal;

void main() {
    viewIndex = vHead;
    vec3 d = normalize(vDirection);
    vec3 n = normalize(vNormal);
    float scalp = smoothstep(-0.03, 0.02, scalpHeight(d));
    vec3 c = mix(view.skinColor.xyz, view.hairColor.xyz * 0.55, scalp);
    float light = view.light.w + (1.0 - view.light.w) * max(dot(n, view.light.xyz) * 0.75 + 0.25, 0.0);
    c *= light;
    if (view.toon.x > 0.5) {
        float v = dot(n, view.light.xyz) * 0.5 + 0.5, soft = max(view.toon.y, 1e-4);
        c = mix(view.skinColor.xyz * mix(vec3(0.80, 0.66, 0.68), vec3(1.0), smoothstep(view.toonShadow.w - soft, view.toonShadow.w + soft, v)), view.toonShadow.xyz, step(0.5, scalp));
    }
    outColor = vec4(encode(c), 1.0);
}
