#version 450
#extension GL_EXT_samplerless_texture_functions : require
// inttex 거절 재료: 한 세트에 utexture2D 와 texture2D — 샘플 타입이 섞임.
layout(set = 0, binding = 0) uniform utexture2D u0;
layout(set = 0, binding = 1) uniform texture2D f0;
layout(location = 0) out vec4 o;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    o = vec4(float(texelFetch(u0, p, 0).r)) + texelFetch(f0, p, 0);
}
