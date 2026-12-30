// 가닥을 펴는 컴퓨트 셋의 공용 자리(hair_sim 뒤에 hair_center → hair_strand → hair_clump 차례, 사이마다 memoryBarrier).
// 이번 프레임에 그릴 머리 전부를 디스패치 하나로: 작업 묶음의 y = 머리.
#include "hair_data.glsl"

layout(local_size_x = 32) in;         // POINTS 이상(hair_strand 는 묶음 하나 = 가닥 하나)

readonly YR_DYNAMIC_SSBO(0, 0, Source) { uvec4 source[]; };
layout(set = 1, binding = 0, std430) readonly buffer Heads { HairHead heads[]; };
layout(set = 2, binding = 0, std430) readonly buffer Sim { vec4 state[]; };
layout(set = 3, binding = 0, std430) buffer Points { vec4 result[]; };

#include "hair_build.glsl"

uvec4 sourceAt(uint cell) { return source[cell]; }
vec4 simAt(uint guide, uint k) { return state[simPointCell(cells, guide, k)]; }
vec4 centerAt(uint clump, uint k) { return result[centerCell(cells, clump, k)]; }
#if HAIR_LIMITS
HairLimit limitOf(uint i) { return heads[gl_WorkGroupID.y].limitTo[i]; }
#endif
#if HAIR_COVERS
HairCover coverOf(uint i) { return heads[gl_WorkGroupID.y].covers[i]; }
#endif

void loadHead() {
    counts = heads[gl_WorkGroupID.y].counts;
    cells = heads[gl_WorkGroupID.y].cells;
    run = heads[gl_WorkGroupID.y].run;
    radii = heads[gl_WorkGroupID.y].radii;
    shape = heads[gl_WorkGroupID.y].shape;
    merge = heads[gl_WorkGroupID.y].merge;
    vary = heads[gl_WorkGroupID.y].vary;
}
