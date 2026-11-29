#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// indirectperf 블록(spec-34 IBe)의 속성 없는 판: 인스턴스 번호(gl_InstanceIndex — firstInstance 0 이라 백엔드마다 같음)로 물체 저장 버퍼를 읽어
// 사각형을 그립니다(indirectcull.vert 의 기록 번호 속성 길과 비용을 견줌). 물체 하나 = vec4 둘(사각형 NDC x0 y0 x1 y1, 색).
layout(set = 0, binding = 0, std430) readonly buffer Objects { vec4 v[]; } objects;

layout(push_constant) uniform Push { vec4 place; } pc;

layout(location = 0) out vec4 outColor;

void main() {
    int i = gl_VertexIndex % 6;
    int c = i < 3 ? i : (i == 3 ? 0 : i - 2);   // 모서리 0 1 2 0 2 3
    uint rec = uint(gl_InstanceIndex);
    vec4 r = objects.v[rec * 2u];
    vec2 q = vec2((c == 1 || c == 2) ? r.z : r.x, c >= 2 ? r.w : r.y);
    outColor = objects.v[rec * 2u + 1u];
    gl_Position = vec4(q.x + pc.place.x, q.y, 0.0, 1.0);
}
