#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 두피만 칠하는 머리 바탕(HairView::scalpOnly): 두피 끝 밑은 버림. hair_head.frag 와 따로인 까닭은 discard 가 있기만 해도 폰이 그 그리기의 깊이 거르기를 끄기 때문.
#include "hair_view.glsl"

layout(location = 0) in vec3 vDirection;
layout(location = 0) out vec4 outColor;

layout(location = 1) flat in uint vHead;
layout(location = 2) in vec3 vNormal;

void main() {
    viewIndex = vHead;
    if (scalpHeight(normalize(vDirection)) < 0.0) { discard; }
    float light = view.light.w + (1.0 - view.light.w) * max(dot(normalize(vNormal), view.light.xyz) * 0.75 + 0.25, 0.0);
    outColor = vec4(encode(view.toon.x > 0.5 ? view.toonShadow.xyz : view.hairColor.xyz * 0.55 * light), 1.0);
}
