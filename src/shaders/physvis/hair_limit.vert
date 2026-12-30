#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 움직임 제한의 도형(진단 — HairView::drawLimits): 인스턴스 = 제한, 경도 64 × 위도 32 칸의 삼각형 띠(hair_head.vert 와 같은 꼴), 자른 높이까지만.
#include "hair_view.glsl"

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec3 vToEye;
layout(location = 2) flat out uint vHead;
layout(location = 3) flat out uint vKeeps;

void main() {
    loadView(pc.draw.x + uint(gl_InstanceIndex) / pc.draw.y);
    vHead = viewIndex;
    uint index = uint(gl_InstanceIndex) % pc.draw.y, bits = view.limitBits.x;
    vKeeps = index == 0u && (bits & LIMIT_KEEPS) != 0u ? 1u : 0u;
    vNormal = vec3(0.0);
    vToEye = vec3(0.0);
    if ((view.limitBits.y >> index & 1u) == 0u || index >= (bits & LIMIT_COUNT)) { gl_Position = nowhere(); return; }
    HairLimit l = viewLimit(index);
    uint v = uint(gl_VertexIndex), at = clamp(v % 132u, 1u, 130u) - 1u;
    uint x = at / 2u, y = v / 132u + 1u - at % 2u;
    float a = float(x % 64u) * 6.2831853 / 64.0, b = float(y) / 32.0 * acos(clamp(l.center.w, -1.0, 1.0));
    vec3 q = vec3(sin(b) * cos(a), cos(b), sin(b) * sin(a));
    // 행은 축 / 반지름이라, 제 길이의 제곱으로 나누면 축 × 반지름.
    vec3 p = l.center.xyz + l.row0.xyz / dot(l.row0.xyz, l.row0.xyz) * q.x + l.row1.xyz / dot(l.row1.xyz, l.row1.xyz) * q.y
           + l.row2.xyz / dot(l.row2.xyz, l.row2.xyz) * q.z;
    vNormal = l.row0.xyz * q.x + l.row1.xyz * q.y + l.row2.xyz * q.z;
    vToEye = view.eye.xyz - p;
    gl_Position = project(p);
}
