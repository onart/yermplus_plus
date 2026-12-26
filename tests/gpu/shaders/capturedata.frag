#version 450
// gpucapturedata 블록(spec-65 FC2): 정적·동적 유니폼과 배열 텍스처를 묶기 위한 것.
#extension GL_EXT_samplerless_texture_functions : require
#include "yr_shader.glsl"

layout(set = 0, binding = 0, std140) uniform Fixed { vec4 scale; };
YR_DYNAMIC_UBO(0, 1, Object) { vec4 tint; } object;
layout(set = 0, binding = 2) uniform texture2DArray layers;

layout(location = 0) in vec4 color;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = color * scale + texelFetch(layers, ivec3(0, 0, 1), 0) * object.tint;
}
