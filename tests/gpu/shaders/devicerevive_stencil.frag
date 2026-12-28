#version 450
#extension GL_EXT_samplerless_texture_functions : require
// devicerevive 블록(spec-62 4단계): 스텐실 보기 16x16 을 x 80~95 에 (스텐실 / 255, 0, 0, 1) 로 찍습니다.
layout(set = 0, binding = 0) uniform utexture2D stencil;

layout(location = 0) out vec4 outColor;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    if (p.x < 80) discard;
    outColor = vec4(float(texelFetch(stencil, ivec2(p.x - 80, p.y), 0).r) / 255.0, 0.0, 0.0, 1.0);
}
