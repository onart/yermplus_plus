#version 450
#include "basic_layout.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec2 inUV;
layout(location = 2) in ivec4 inIndices;

layout(location = 0) out vec2 outUV;
layout(location = 1) flat out int outIndex;

void main() {
    outUV = inUV;
    outIndex = inIndices.x;
    gl_Position = frame.viewProj * object.model * vec4(inPosition, 1.0) + push.offset;
}
