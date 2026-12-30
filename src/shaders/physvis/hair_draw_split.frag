#version 450
#extension GL_EXT_samplerless_texture_functions : require
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 그리기로 펴기 1/4: 다발마다 기준 가닥 여섯의 남는 무게(hair_build.glsl 의 keepOf, 반정밀도 둘씩). 조각 하나 = 다발 하나.
#define HAIR_FROM 0
#include "hair_draw_build.glsl"

layout(location = 0) out uvec4 outKeep;

void main() {
    loadHead();
    outKeep = uvec4(0u);
    uint clump = ownClump(1u).x;
    if (clump >= counts.x) { return; }
    HairRoot r = loadRoot(clumpCell(cells, clump));
    uint lead = leadOf(r);
    vec3 a = vec3(0.0), b = vec3(0.0);
    for (uint k = 1u; k < POINTS; ++k) {
        vec3 moved = movedOf(lead, k);
        a = max(a, vec3(apartOf(r, 0u, k, moved), apartOf(r, 1u, k, moved), apartOf(r, 2u, k, moved)));
        b = max(b, vec3(apartOf(r, 3u, k, moved), apartOf(r, 4u, k, moved), apartOf(r, 5u, k, moved)));
    }
    outKeep = uvec4(packHalf2x16(vec2(keepOf(a.x), keepOf(a.y))), packHalf2x16(vec2(keepOf(a.z), keepOf(b.x))), packHalf2x16(vec2(keepOf(b.y), keepOf(b.z))), 0u);
}
