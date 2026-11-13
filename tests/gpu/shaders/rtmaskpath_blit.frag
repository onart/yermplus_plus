#version 450
#extension GL_EXT_samplerless_texture_functions : require
// rtmaskpath 블록의 찍는 패스: 세 칸(forward | forward+ | deferred)의 결과를 같은 자리에서 옮깁니다(칸마다 상수 번호로 읽음).
layout(set = 0, binding = 0) uniform texture2D results[3];
layout(push_constant) uniform Push { int panelWidth; } pc;
layout(location = 0) out vec4 color;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    int w = pc.panelWidth;
    if (p.x < w) { color = texelFetch(results[0], p, 0); }
    else if (p.x < 2 * w) { color = texelFetch(results[1], ivec2(p.x - w, p.y), 0); }
    else { color = texelFetch(results[2], ivec2(p.x - 2 * w, p.y), 0); }
}
