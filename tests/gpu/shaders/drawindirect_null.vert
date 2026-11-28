#version 450
// drawindirect 블록(spec-34 IBa): 널 메시 사각형(정점 6 개 = 삼각형 둘). 띠 왼쪽 NDC place.x 부터 너비 place.y, 높이는 화면 전체
// (y 는 −1~1 이라 클립 규약의 y 뒤집기와 무관). 색은 push 그대로.
layout(push_constant) uniform Push {
    vec4 color;
    vec4 place;   // x 띠 왼쪽(NDC), y 띠 너비(NDC)
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    int i = gl_VertexIndex % 6;
    int c = i < 3 ? i : (i == 3 ? 0 : i - 2);   // 모서리 0 1 2 0 2 3
    vec2 q = vec2((c == 1 || c == 2) ? 1.0 : 0.0, c >= 2 ? 1.0 : -1.0);
    outColor = pc.color;
    gl_Position = vec4(pc.place.x + q.x * pc.place.y, q.y, 0.0, 1.0);
}
