// basic.vert·basic.frag 가 같이 쓰는 세트 선언.
#include "yr_shader.glsl"

layout(set = 0, binding = 0, std140) uniform Frame {
    mat4 viewProj;
    vec4 time;
} frame;

YR_DYNAMIC_UBO(1, 0, Object) {
    mat4 model;
    vec4 color;
} object;
layout(set = 1, binding = 1) uniform texture2D albedo;
layout(set = 1, binding = 2) uniform sampler albedoSampler;

layout(push_constant) uniform Push {
    vec4 tint;
    vec4 offset;
} push;
