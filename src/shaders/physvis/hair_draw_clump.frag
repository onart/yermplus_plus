#version 450
#extension GL_EXT_samplerless_texture_functions : require
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 그리기로 펴기 4/4: 다발 상태. fromTexture = 가닥마다 벗어난 만큼.
#define HAIR_FROM 1
#include "hair_draw_build.glsl"

layout(location = 0) out uvec4 outState;

void main() {
    loadHead();
    outState = uvec4(0u);
    uvec2 own = ownClump(POINTS);
    if (own.x >= counts.x) { return; }
    uvec4 rest = sourceAt(clumpCell(cells, own.x) + 2u);
    uint step = run.z, first = rest.z, count = rest.w & 0xFFFFu, used = 0u;
    float sum = 0.0;
    for (uint n = (step - first % step) % step; n < count; n += step) {
        vec3 o = uintBitsToFloat(texelFetch(fromTexture, strandTexel(cells.z, (first + n) / step, own.y), 0).xyz);
        sum += dot(o, o);
        ++used;
    }
    outState = floatBitsToUint(clumpState(sum, used, count, step));
}
