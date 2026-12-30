#version 450
#extension GL_EXT_samplerless_texture_functions : require
// intformat 블록: 올린 RGBA32_UINT 텍스처(16×16)를 texelFetch 로 읽어 RGBA32_UINT 타깃에. 칸은 gl_FragCoord 의 텍셀 — 백엔드의 행 순서가 뒤집혀도 드러나게.
layout(set = 0, binding = 0) uniform utexture2D dataWide;
layout(location = 0) out uvec4 outWide;

void main() { outWide = texelFetch(dataWide, ivec2(gl_FragCoord.xy), 0) ^ uvec4(0x5A5A5A5Au, 0u, 0x80000000u, 1u); }
