#version 450
// dispatchindirect 블록(spec-34 IBa): GPU 가 쓴 인자로 그리는 막대. 널 메시 정점 6 개 = 사각형, 인스턴스 i 는 NDC x 0.25 + 0.15 i 부터 너비 0.075
// (640 폭이면 픽셀 400 + 48 i 부터 24), 높이는 화면 전체(클립 규약의 y 뒤집기와 무관). 인자의 firstInstance 는 0 이라 인스턴스 번호는 어느
// 백엔드든 0 부터입니다.
layout(location = 0) out vec4 outColor;

void main() {
    int i = gl_VertexIndex % 6;
    int c = i < 3 ? i : (i == 3 ? 0 : i - 2);   // 모서리 0 1 2 0 2 3
    vec2 q = vec2((c == 1 || c == 2) ? 1.0 : 0.0, c >= 2 ? 1.0 : -1.0);
    float left = 0.25 + float(gl_InstanceIndex) * 0.15;
    outColor = vec4(1.0);
    gl_Position = vec4(left + q.x * 0.075, q.y, 0.0, 1.0);
}
