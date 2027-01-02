#version 450
#extension GL_EXT_samplerless_texture_functions : require
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 그리기로 도는 시뮬, 이 패스가 셈하지 않는 칸을 그대로 넘김(두 벌을 번갈아 쓰므로).
#include "hair_draw.glsl"

layout(location = 0) out uvec4 outPlace;
layout(location = 1) out uvec4 outSpeed;

void main() {
    outPlace = texelFetch(placeTexture, ivec2(gl_FragCoord.xy), 0);
    outSpeed = texelFetch(speedTexture, ivec2(gl_FragCoord.xy), 0);
}
