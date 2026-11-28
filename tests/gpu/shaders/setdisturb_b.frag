#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// setdisturb 블록의 레이아웃 B 그리기: 세트 0 은 비워 두고 세트 1 저장 버퍼의 칸 pc.info.x 를 RGBA8 로 풀어 칠합니다.
layout(set = 1, binding = 0, std430) readonly buffer In { uint w[]; };
layout(push_constant) uniform Push { ivec4 info; } pc;
layout(location = 0) out vec4 color;

void main() {
    color = unpackUnorm4x8(w[pc.info.x]);
}
