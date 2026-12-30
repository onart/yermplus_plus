#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 화면 전체 삼각형(HairLines). push.params.x = 1 이면 클립의 y 가 위라 뒤집음(원본 0 행이 타깃 위).
layout(push_constant) uniform Push {
    vec4 params;
    vec4 line;
} pc;
layout(location = 0) out vec2 vUv;

void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    vUv = vec2(p.x, pc.params.x > 0.5 ? 1.0 - p.y : p.y);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
