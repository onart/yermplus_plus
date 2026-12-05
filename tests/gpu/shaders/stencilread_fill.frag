#version 450
// stencilread 블록(spec-38 GB④): 깊이만 있는 패스에서 사각형 [rect.xy, rect.zw) 안만 남기고 버립니다 — 색을 쓰지 않고, 스텐실은
// 파이프라인의 연산(REPLACE·PLUS1_CLAMP)이 씁니다. x·y 는 그 하위 자원의 픽셀(gl_FragCoord, 메모리 행 = y).
layout(push_constant) uniform Push {
    vec4 rect;
} push;

void main() {
    vec2 p = floor(gl_FragCoord.xy);
    if (p.x < push.rect.x || p.y < push.rect.y || p.x >= push.rect.z || p.y >= push.rect.w) discard;
}
