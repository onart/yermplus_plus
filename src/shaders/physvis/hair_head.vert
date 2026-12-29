#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 머리 바탕(타원체 또는 모델의 겉면 — HairGroom 「머리의 꼴」): 정점 버퍼 없이 경도 64 × 위도 32 칸의 삼각형 띠(줄마다 양 끝 정점을 한 번 더 내어 다음 줄로 이음).
#include "hair_data.glsl"
#include "hair_view.glsl"

readonly YR_DYNAMIC_SSBO(0, 0, Source) { uvec4 source[]; };

layout(location = 0) out vec3 vDirection;

layout(location = 1) flat out uint vHead;
layout(location = 2) out vec3 vNormal;

vec3 surface(vec3 d) {
    vec2 f;
    uint cell = headAt(d, f);
    return d * view.headRadii.xyz * headMix(source[headCell(view.counts, view.cells) + cell], f);
}

void main() {
    viewIndex = pc.draw.x + uint(gl_InstanceIndex) / pc.draw.y;
    vHead = viewIndex;
    vDirection = vec3(0.0, 1.0, 0.0);
    if (view.flags.x != pc.draw.w) { vNormal = vec3(0.0); gl_Position = nowhere(); return; }
    uint v = uint(gl_VertexIndex), at = clamp(v % 132u, 1u, 130u) - 1u;
    uint x = at / 2u, y = v / 132u + 1u - at % 2u;
    float a = float(x % 64u) * 6.2831853 / 64.0, b = float(y) * 3.1415927 / 32.0;
    vDirection = vec3(sin(b) * cos(a), cos(b), sin(b) * sin(a));
    vec3 p = surface(vDirection);
    // 이웃한 두 방향의 자리에서 면의 방향.
    vec3 side = normalize(cross(abs(vDirection.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), vDirection)), up = cross(vDirection, side);
    const float NEAR = 0.05;
    vNormal = normalize(cross(surface(normalize(vDirection + side * NEAR)) - p, surface(normalize(vDirection + up * NEAR)) - p));
    // 두피만 칠할 때는 그 밑의 모델이 뚫고 나오지 않게 띄움 — 겉면 표(32 × 32)와 이 띠가 메시보다 안으로 드는 만큼(보드의 모델에서 1.2%)보다 크게.
    gl_Position = project(p * (view.flags.x == 2u ? 1.014 : 1.0));
}
