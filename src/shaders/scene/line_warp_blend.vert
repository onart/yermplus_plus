#version 450
// 비틀어 섞기 패스(LineWarpBlend) 정점 셰이더: 정점 버퍼 없는 전체 화면 삼각형(정점 셋, 오프스크린 — 뒤집기·회전 없음).
// push 는 조각 셰이더(line_warp_blend.frag)와 같은 블록(spec-47b MK1 에서 tonemap.vert 의 vec4 하나를 넘어 따로 둠).
layout(push_constant) uniform Push {
    vec4 params;
    ivec4 slots;
} push;

layout(location = 0) out vec2 outUV;

void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    outUV = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
