#version 450
// depthload 거절 재료: 샘플러 자리를 가리킴.
layout(set = 0, binding = 0) uniform texture2D color;
layout(set = 0, binding = 1) uniform sampler s;
#pragma yr_depth_load(0, 1)
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o;
void main() { o = texture(sampler2D(color, s), uv); }
