#version 450
// 툴 ID 패스(spec-17 T3, yr_tool_idpass.h): 노드를 화면 밖 타깃에 노드 번호로 다시 그립니다. 위치만 읽고(정점 간격은 파이프라인이 메시에
// 맞춤), 변환은 push 의 mvp(투영 × 뷰 × 모델, 패스의 클립 규약)입니다. push.id.x = 쓸 값(고르기는 칸 번호 + 1 — uint, 윤곽은 보지 않음).
layout(push_constant) uniform Push {
    mat4 mvp;
    uvec4 id;
} push;

layout(location = 0) in vec3 inPosition;

void main() {
    gl_Position = push.mvp * vec4(inPosition, 1.0);
}
