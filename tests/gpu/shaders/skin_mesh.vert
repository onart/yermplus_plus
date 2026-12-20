#version 450
// skin 블록(spec-58 AN4): 스키닝 출력 메시(Lit FLOAT 48 바이트, 위치만 읽음)를 NDC 그대로. push x = y 부호(클립 규약이 y 를 뒤집으면 -1 —
// 그림의 위아래가 백엔드마다 같게).
layout(location = 0) in vec3 inPosition;
layout(push_constant) uniform Push { vec4 a; } pc;

void main() {
    gl_Position = vec4(inPosition.x, inPosition.y * pc.a.x, 0.5, 1.0);
}
