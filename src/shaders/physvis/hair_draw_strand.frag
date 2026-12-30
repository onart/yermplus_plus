#version 450
#extension GL_EXT_samplerless_texture_functions : require
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 그리기로 펴기 3/4: 가닥 점.
#define HAIR_FROM 1
#include "hair_draw_build.glsl"

layout(location = 0) out uvec4 outPoint;
layout(location = 1) out uvec4 outOffset;

void main() {
    loadHead();
    outPoint = outOffset = uvec4(0u);
    uvec2 own = ownStrand();
    if (own.x >= counts.y || own.x % run.z != 0u) { return; }
    vec4 point, offset;
    strandPoint(own.x, own.y, point, offset);
    outPoint = floatBitsToUint(point);
    outOffset = floatBitsToUint(offset);
}
