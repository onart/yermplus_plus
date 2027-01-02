// 그리기로 펴기 3/4: 가닥 점. 셰이더는 컴퓨트처럼 셋(HAIR_LIMITS·HAIR_COVERS).
#define HAIR_FROM 1
#include "hair_draw_build.glsl"

layout(location = 0) out uvec4 outPoint;
layout(location = 1) out uvec4 outOffset;

void main() {
    loadHead();
    outPoint = outOffset = uvec4(0u);
    uvec2 own = ownStrand();
    uint strand = own.x * run.z;
    if (strand >= counts.y) { return; }
    vec4 point, offset;
    strandPoint(strand, own.y, point, offset);
    outPoint = floatBitsToUint(point);
    outOffset = floatBitsToUint(offset);
}
