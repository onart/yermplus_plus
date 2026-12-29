#version 450
// 보드의 2D 모자(hb_hat.h): 머리에 붙은 판 하나. 깊이는 쓰지 않음.
layout(location = 0) out vec2 vUv;

layout(push_constant) uniform Push {
    vec4 clip0, clip1, clip3;   // 세계 → 클립의 x·y·w(행)
    vec4 center;                // w = sRGB 로 쓰는 타깃이면 1
    vec4 right, up;             // 한가운데에서 가장자리까지(세계)
} pc;

void main() {
    int corner = gl_VertexIndex < 3 ? gl_VertexIndex : 6 - gl_VertexIndex;   // 0 1 2, 3 2 1
    vec2 at = vec2(float(corner & 1), float(corner >> 1)) * 2.0 - 1.0;
    vec4 world = vec4(pc.center.xyz + pc.right.xyz * at.x + pc.up.xyz * at.y, 1.0);
    vUv = vec2(at.x, -at.y) * 0.5 + 0.5;
    float w = dot(pc.clip3, world);
    gl_Position = vec4(dot(pc.clip0, world), dot(pc.clip1, world), 0.5 * w, w);
}
