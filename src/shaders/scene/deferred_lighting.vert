#version 450
// 빌트인 조명 패스(DeferredLighting) 정점 셰이더: 정점 버퍼 없는 전체 화면 삼각형(정점 셋). 클립 xy 를 조각으로 넘겨 깊이와 함께
// 보기의 viewProj 역으로 월드 위치를 냅니다(viewProj 가 패스의 규약·회전을 담으므로 회전한 클립 그대로). push.params.x = 화면 회전.
layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) out vec2 outClip;

void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    vec2 c = p * 2.0 - 1.0;
    int r = int(push.params.x + 0.5);
    c = r == 1 ? vec2(-c.y, c.x) : r == 2 ? -c : r == 3 ? vec2(c.y, -c.x) : c;
    outClip = c;
    gl_Position = vec4(c, 0.0, 1.0);
}
