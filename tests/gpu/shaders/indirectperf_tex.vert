#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// indirectperf 블록(spec-34 IBe)의 텍스처 판: 기록 번호 속성으로 물체 저장 버퍼(세트 2)를 읽어 사각형을 그리고, 텍스처 칸(기록 번호 mod 64)과 UV 를
// 넘깁니다(세트 판 tableset.frag·표 판 texturetable.frag 가 받음 — 둘 다 세트 0·1 을 쓰므로 물체는 세트 2).
layout(location = 0) in uint inRecord;

layout(set = 2, binding = 0, std430) readonly buffer Objects { vec4 v[]; } objects;

layout(push_constant) uniform Push { vec4 place; } pc;

layout(location = 0) flat out uint outSlot;
layout(location = 1) out vec2 outUv;

void main() {
    int i = gl_VertexIndex % 6;
    int c = i < 3 ? i : (i == 3 ? 0 : i - 2);
    vec2 uv = vec2((c == 1 || c == 2) ? 1.0 : 0.0, c >= 2 ? 1.0 : 0.0);
    vec4 r = objects.v[inRecord * 2u];
    vec2 q = vec2(uv.x > 0.5 ? r.z : r.x, uv.y > 0.5 ? r.w : r.y);
    outSlot = inRecord % 64u;
    outUv = uv;
    gl_Position = vec4(q.x + pc.place.x, q.y, 0.0, 1.0);
}
