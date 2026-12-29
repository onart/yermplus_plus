#version 450
// 픽셀아트 결과를 키워 그리는 판(PixelArt::draw).
layout(push_constant) uniform Push {
    vec4 rect;      // 왼쪽 위와 크기(아래로 -1 ~ 1)
    vec4 target;    // x = 아래쪽이 클립의 어느 부호인가, y = sRGB 로 쓰는 타깃이면 1
} pc;
layout(location = 0) out vec2 vUv;

void main() {
    int corner = gl_VertexIndex < 3 ? gl_VertexIndex : 6 - gl_VertexIndex;
    vUv = vec2(float(corner & 1), float(corner >> 1));
    vec2 at = pc.rect.xy + pc.rect.zw * vUv;
    gl_Position = vec4(at.x, at.y * pc.target.x, 0.5, 1.0);
}
