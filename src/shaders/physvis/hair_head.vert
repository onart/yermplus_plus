#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 머리 타원체(바탕): 정점 버퍼 없이 경도 64 × 위도 32 칸.
#include "hair_view.glsl"

layout(location = 0) out vec3 vDirection;

void main() {
    uint v = uint(gl_VertexIndex), corner = v % 6u, cell = v / 6u;
    uint x = cell % 64u + ((corner == 1u || corner == 2u || corner == 4u) ? 1u : 0u);
    uint y = cell / 64u + ((corner == 2u || corner == 4u || corner == 5u) ? 1u : 0u);
    float a = float(x % 64u) * 6.2831853 / 64.0, b = float(y) * 3.1415927 / 32.0;
    vDirection = vec3(sin(b) * cos(a), cos(b), sin(b) * sin(a));
    gl_Position = project(vDirection * view.headRadii.xyz);
}
