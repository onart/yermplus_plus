#version 450
#extension GL_EXT_samplerless_texture_functions : require
// intformat 블록: 올린 RGBA32_UINT 텍스처(16×16)를 texelFetch 로 읽어 RGBA32_UINT 타깃에. 칸은 gl_FragCoord 의 텍셀 — 백엔드의 행 순서가 뒤집혀도 드러나게.
layout(set = 0, binding = 0) uniform utexture2D dataWide;
// 안 쓰지만 받아 둠: D3D 는 정점 출력과 차례가 맞아야 하고, 빼면 SV_Position 의 자리가 어긋남(d3d11 알림, d3d12 파이프라인 거절).
layout(location = 0) in vec2 inPixel;
layout(location = 0) out uvec4 outWide;

void main() { outWide = texelFetch(dataWide, ivec2(gl_FragCoord.xy), 0) ^ uvec4(0x5A5A5A5Au, 0u, 0x80000000u, 1u); }
