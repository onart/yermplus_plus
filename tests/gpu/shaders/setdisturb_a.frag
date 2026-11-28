#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// setdisturb 블록의 레이아웃 A 그리기: 세트 0 저장 버퍼의 칸 pc.info.x 를 RGBA8 로 풀어 칠합니다.
layout(set = 0, binding = 0, std430) readonly buffer In { uint v[]; };
layout(push_constant) uniform Push { ivec4 info; } pc;
layout(location = 0) out vec4 color;

void main() {
    color = unpackUnorm4x8(v[pc.info.x]);
}
