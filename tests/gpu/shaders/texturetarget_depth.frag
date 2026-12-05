#version 450
// texturetarget 블록(spec-38 GB①): 깊이 큐브의 면 하나에 깊이 (40 id + 2 x + (y + 0.5) / 32) / 255 를 씁니다(D32_FLOAT 라 그대로 남음).
// 찍는 셰이더가 같은 값을 기대 깊이로 셈해 둘레 비교 두 번으로 맞춥니다(texturetarget_show.frag) — 칸마다 다른 값이라 면·텍셀이 어긋나면 틀림.
layout(push_constant) uniform Push {
    vec4 select;   // x = 면
} push;

void main() {
    vec2 p = floor(gl_FragCoord.xy);
    gl_FragDepth = (40.0 * push.select.x + 2.0 * p.x + (p.y + 0.5) / 32.0) / 255.0;
}
