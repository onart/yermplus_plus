#version 450
// texturetarget 블록(spec-38 GB①): 텍스처 타깃 (layer, mip) 하나를 채웁니다. 색 = ((40 id + 20 mip) / 255, 8 x / 255, 8 y / 255, 1) — x·y 는
// 그 하위 자원의 픽셀(gl_FragCoord, 메모리 행 = y). push.select.z > 0.5 면 x ≥ 8 을 버립니다(LOAD 시험: 오른쪽은 앞 패스의 지움 값이 남음).
layout(push_constant) uniform Push {
    vec4 select;   // x = id(면·층), y = 밉, z = 오른쪽 버림
} push;

layout(location = 0) out vec4 outColor;

void main() {
    vec2 p = floor(gl_FragCoord.xy);
    if (push.select.z > 0.5 && p.x >= 8.0) discard;
    outColor = vec4((40.0 * push.select.x + 20.0 * push.select.y) / 255.0, p.x * 8.0 / 255.0, p.y * 8.0 / 255.0, 1.0);
}
