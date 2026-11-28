#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// indirectcull 블록(spec-34 IBb): 인스턴스 속성으로 읽은 기록 번호(간접 인자의 firstInstance 가 고른 칸)로 물체 저장 버퍼를 읽어
// 그 사각형을 그립니다. 물체 하나 = vec4 둘(사각형 NDC x0 y0 x1 y1, 색). 널 메시 정점 6 개 = 사각형. push.place.x 는 판의 x 밀기(NDC).
layout(location = 0) in uint inRecord;

layout(set = 0, binding = 0, std430) readonly buffer Objects { vec4 v[]; } objects;

layout(push_constant) uniform Push { vec4 place; } pc;

layout(location = 0) out vec4 outColor;

void main() {
    int i = gl_VertexIndex % 6;
    int c = i < 3 ? i : (i == 3 ? 0 : i - 2);   // 모서리 0 1 2 0 2 3
    vec4 r = objects.v[inRecord * 2u];
    vec2 q = vec2((c == 1 || c == 2) ? r.z : r.x, c >= 2 ? r.w : r.y);
    outColor = objects.v[inRecord * 2u + 1u];
    gl_Position = vec4(q.x + pc.place.x, q.y, 0.0, 1.0);
}
