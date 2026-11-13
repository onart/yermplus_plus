#version 450
// 툴 격자(spec-17 T3 P7): XZ 평면(y = 0)의 사각형 하나. 메시는 (-1, 0, -1)~(1, 0, 1) 이고 push.place 가 자리를 정합니다
// (x·y = 가운데의 월드 x·z, z = 반 너비, w = 작은 칸 크기). 조각 셰이더가 선을 그립니다.
layout(push_constant) uniform Push {
    mat4 viewProj;
    vec4 place;
    vec4 camera;   // xyz = 카메라 월드 자리, w = 흐려져 사라지는 거리
    vec4 color;
} push;

layout(location = 0) in vec3 inPosition;
layout(location = 0) out vec3 outWorld;

void main() {
    vec3 w = vec3(push.place.x + inPosition.x * push.place.z, 0.0, push.place.y + inPosition.z * push.place.z);
    outWorld = w;
    gl_Position = push.viewProj * vec4(w, 1.0);
}
