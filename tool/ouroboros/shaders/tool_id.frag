#version 450
// 툴 ID 패스 고르기 조각 셰이더: push.id.x(칸 번호 + 1)를 정수 타깃 R32_UINT 에 그대로 씁니다(G10c — 블렌드 없음).
layout(push_constant) uniform Push {
    mat4 mvp;
    uvec4 id;
} push;

layout(location = 0) out uint outId;

void main() {
    outId = push.id.x;
}
