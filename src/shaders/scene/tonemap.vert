#version 450
// 빌트인 톤 매핑 패스(ToneMapper) 정점 셰이더: 정점 버퍼 없는 전체 화면 삼각형(정점 셋).
// push.params: x = 1 이면 타깃 클립 규약의 y 가 위(+)라 v 를 뒤집어 원본 0 행이 타깃 위에 오게 함, y = 화면 회전(1/4 바퀴 수,
// 클립 (x, y) 에 1: (-y, x), 2: (-x, -y), 3: (y, -x)), z = 노출, w = 곡선.
layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) out vec2 outUV;

void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    outUV = vec2(p.x, push.params.x > 0.5 ? 1.0 - p.y : p.y);
    vec2 c = p * 2.0 - 1.0;
    int r = int(push.params.y + 0.5);
    c = r == 1 ? vec2(-c.y, c.x) : r == 2 ? -c : r == 3 ? vec2(c.y, -c.x) : c;
    gl_Position = vec4(c, 0.0, 1.0);
}
