#version 450
#extension GL_EXT_samplerless_texture_functions : require
// stencilread 블록(spec-38 GB④): 세 스텐실 보기를 texelFetch(...).r 로 읽어 (스텐실 / 255, 구역 / 255, 0, 1) 로 찍습니다.
//   y 0~31   x 0~63    구역 1: 자체 패스 깊이 64x32 의 RenderPass::stencilTarget()(utexture2D)
//   y 32~47  x 0~47    구역 2: 2D 배열 16x16 층 l = x / 16 의 Texture::stencil()(utexture2DArray)
//            x 48~143  구역 3: 큐브 16x16 면 f = (x - 48) / 16 의 Texture::stencil()(면 6 층의 utexture2DArray)
//   그 밖     0
layout(set = 0, binding = 0) uniform utexture2D own;
layout(set = 0, binding = 1) uniform utexture2DArray layers;
layout(set = 0, binding = 2) uniform utexture2DArray cube;

layout(location = 0) out vec4 outColor;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    outColor = vec4(0.0);
    if (p.y < 32 && p.x < 64) {
        outColor = vec4(float(texelFetch(own, p, 0).r) / 255.0, 1.0 / 255.0, 0.0, 1.0);
    }
    else if (p.y >= 32 && p.y < 48 && p.x < 48) {
        int l = p.x / 16;
        outColor = vec4(float(texelFetch(layers, ivec3(p.x - l * 16, p.y - 32, l), 0).r) / 255.0, 2.0 / 255.0, 0.0, 1.0);
    }
    else if (p.y >= 32 && p.y < 48 && p.x < 144) {
        int f = (p.x - 48) / 16;
        outColor = vec4(float(texelFetch(cube, ivec3(p.x - 48 - f * 16, p.y - 32, f), 0).r) / 255.0, 3.0 / 255.0, 0.0, 1.0);
    }
}
