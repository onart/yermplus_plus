#version 450
#extension GL_EXT_samplerless_texture_functions : require
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 그리기로 펴기 2/4: 다발 한가운데의 곡선.
#define HAIR_FROM 1
#include "hair_draw_build.glsl"

layout(location = 0) out uvec4 outCenter;

void main() {
    loadHead();
    outCenter = uvec4(0u);
    uvec2 own = ownClump(POINTS);
    if (own.x >= counts.x) { return; }
    uvec4 keep = texelFetch(fromTexture, ivec2(own.x % CLUMPS_ROW, int(gl_FragCoord.y)), 0);
    outCenter = floatBitsToUint(centerPoint(loadRoot(clumpCell(cells, own.x)), own.y, unpackHalf2x16(keep.x), unpackHalf2x16(keep.y), unpackHalf2x16(keep.z)));
}
