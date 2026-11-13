#version 450
// inttex 거절 재료: 정수 결합 샘플러(usampler2D) — utexture2D + texelFetch 를 써야 함.
layout(set = 0, binding = 0) uniform usampler2D u0;
layout(location = 0) out vec4 o;
void main() {
    o = vec4(float(texelFetch(u0, ivec2(gl_FragCoord.xy), 0).r));
}
