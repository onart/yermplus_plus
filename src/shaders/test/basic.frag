#version 450
#include "basic_layout.glsl"

layout(location = 0) in vec2 uv;
layout(location = 1) flat in int index;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 c = texture(sampler2D(albedo, albedoSampler), uv) * object.color * push.tint;
    outColor = c + frame.time.xxxx * float(index);
}
