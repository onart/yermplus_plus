// 그리기로 펴는 조각들의 공용 자리(HairDrawSim). HAIR_FROM 1 이면 앞 패스가 낸 것을 fromTexture(세트 2)로 읽습니다.
#include "hair_draw.glsl"
#include "hair_build.glsl"

layout(location = 0) flat in uint vHead;
#if HAIR_FROM
layout(set = 2, binding = 0) uniform utexture2D fromTexture;
#endif

void loadHead() {
    counts = headBits(vHead, HEAD_COUNTS);
    cells = headBits(vHead, HEAD_CELLS_AT);
    run = headBits(vHead, HEAD_RUN);
    radii = uintBitsToFloat(headBits(vHead, HEAD_RADII));
    shape = uintBitsToFloat(headBits(vHead, HEAD_SHAPE));
    merge = uintBitsToFloat(headBits(vHead, HEAD_MERGE));
    vary = uintBitsToFloat(headBits(vHead, HEAD_VARY));
}
// 이 조각의 다발(이나 가닥)과 마디.
uvec2 ownClump(uint width) {
    uvec2 at = uvec2(gl_FragCoord.xy);
    return uvec2((at.y - (cells.z >> 16u)) * CLUMPS_ROW + at.x / width, at.x % width);
}
uvec2 ownStrand() {
    uvec2 at = uvec2(gl_FragCoord.xy);
    return uvec2((at.y - (cells.z & 0xFFFFu)) * STRANDS_ROW + at.x / POINTS, at.x % POINTS);
}

vec4 simAt(uint guide, uint k) { return uintBitsToFloat(texelFetch(placeTexture, stateTexel(vHead * headBits(vHead, HEAD_VARY).w + guide, k), 0)); }
#if HAIR_FROM
vec4 centerAt(uint clump, uint k) { return uintBitsToFloat(texelFetch(fromTexture, clumpTexel(cells.z, clump, k), 0)); }
#else
vec4 centerAt(uint clump, uint k) { return vec4(0.0); }
#endif
#if HAIR_LIMITS
HairLimit limitOf(uint i) { return headLimit(vHead, HEAD_LIMITS_TO, i); }
#endif
#if HAIR_COVERS
HairCover coverOf(uint i) { return headCover(vHead, i); }
#endif
