#version 450
// 툴 ID 패스 조각 셰이더: push.id.x 를 그대로 씁니다(타깃 R32_FLOAT 는 정수 값 그대로 — 2^24 까지 정확, R8_UNORM 은 가림 1).
layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 id;
} push;

layout(location = 0) out float outId;

void main() {
    outId = push.id.x;
}
