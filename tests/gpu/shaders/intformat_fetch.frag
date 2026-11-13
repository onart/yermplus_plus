#version 450
#extension GL_EXT_samplerless_texture_functions : require
// intformat 블록(spec-04r G10c): 올린 정수 텍스처(16×16)를 texelFetch 로 읽어 정수 타깃에 씁니다. 세트 0 은 utexture2D 둘(R32_UINT·RG32_UINT),
// 세트 1 은 itexture2D(R32_SINT) — 한 세트의 샘플 타입은 하나입니다(ShaderSetLayout::sampleType).
layout(set = 0, binding = 0) uniform utexture2D dataU;
layout(set = 0, binding = 1) uniform utexture2D dataRG;
layout(set = 1, binding = 0) uniform itexture2D dataI;

layout(location = 0) in vec2 inPixel;

layout(location = 0) out vec4 outColor;
layout(location = 1) out uint outU;
layout(location = 2) out int outI;
layout(location = 3) out uvec2 outRG;

void main() {
    ivec2 p = ivec2(uvec2(inPixel) & 15u);
    outColor = vec4(0.0, 1.0, 0.0, 1.0);
    outU = texelFetch(dataU, p, 0).r ^ 0x5A5A5A5Au;
    outI = texelFetch(dataI, p, 0).r - 7;
    outRG = texelFetch(dataRG, p, 0).rg + uvec2(1u, 2u);
}
