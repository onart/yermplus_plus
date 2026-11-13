#version 450
#extension GL_EXT_samplerless_texture_functions : require
// inttex 재료: 세트 0 utexture2D 둘(UINT), 세트 1 itexture2D(INT), 세트 2 texture2D + 샘플러(FLOAT) — sampleType 2·1·0.
layout(set = 0, binding = 0) uniform utexture2D u0;
layout(set = 0, binding = 1) uniform utexture2D u1;
layout(set = 1, binding = 0) uniform itexture2D i0;
layout(set = 2, binding = 0) uniform texture2D f0;
layout(set = 2, binding = 1) uniform sampler s0;
layout(location = 0) out vec4 o;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    o = vec4(float(texelFetch(u0, p, 0).r + texelFetch(u1, p, 0).r), float(texelFetch(i0, p, 0).r), 0.0, 0.0)
      + texture(sampler2D(f0, s0), vec2(0.5));
}
