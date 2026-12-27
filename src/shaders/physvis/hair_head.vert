#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 머리 타원체(바탕): 정점 버퍼 없이 경도 64 × 위도 32 칸의 삼각형 띠(줄마다 양 끝 정점을 한 번 더 내어 다음 줄로 이음).
#include "hair_view.glsl"

layout(location = 0) out vec3 vDirection;

layout(location = 1) flat out uint vHead;

void main() {
    viewIndex = pc.draw.x + uint(gl_InstanceIndex) / pc.draw.y;
    vHead = viewIndex;
    if (view.flags.x == 0u) { gl_Position = nowhere(); return; }
    uint v = uint(gl_VertexIndex), at = clamp(v % 132u, 1u, 130u) - 1u;
    uint x = at / 2u, y = v / 132u + 1u - at % 2u;
    float a = float(x % 64u) * 6.2831853 / 64.0, b = float(y) * 3.1415927 / 32.0;
    vDirection = vec3(sin(b) * cos(a), cos(b), sin(b) * sin(a));
    gl_Position = project(vDirection * view.headRadii.xyz);
}
