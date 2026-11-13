#version 450
// inttex 거절 재료: 정수 텍스처를 샘플러와 짝지어 읽음(texture) — texelFetch 만 됨.
layout(set = 0, binding = 0) uniform utexture2D u0;
layout(set = 1, binding = 0) uniform sampler s0;
layout(location = 0) out vec4 o;
void main() {
    o = vec4(float(texture(usampler2D(u0, s0), vec2(0.5)).r));
}
