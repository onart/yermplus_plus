#version 450
#extension GL_EXT_samplerless_texture_functions : require
// subpass 블록의 찍는 패스: 왼쪽 절반은 사슬 결과, 오른쪽 절반은 보통 경로 결과를 같은 자리에서 옮깁니다.
layout(set = 0, binding = 0) uniform texture2D results[2];
layout(push_constant) uniform Push { int halfWidth; } pc;
layout(location = 0) out vec4 color;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    color = p.x < pc.halfWidth ? texelFetch(results[0], p, 0) : texelFetch(results[1], ivec2(p.x - pc.halfWidth, p.y), 0);
}
