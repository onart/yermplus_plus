#version 450
#extension GL_EXT_samplerless_texture_functions : require
#pragma yr_backends(vulkan, d3d12)
// probeconv 블록의 찍는 패스: 작은 안쪽 결과(블록이 정한 크기)를 시험 틀 크기로 가장 가까운 텍셀로 늘립니다.
layout(set = 0, binding = 0) uniform texture2D result;
layout(push_constant) uniform Push { ivec4 size; } pc;   // 안쪽 너비·높이, 찍는 너비·높이
layout(location = 0) out vec4 color;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    color = texelFetch(result, p * pc.size.xy / pc.size.zw, 0);
}
