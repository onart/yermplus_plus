// 가닥을 펴는 컴퓨트 셋의 공용 자리(hair_sim 뒤에 hair_center → hair_strand → hair_clump 차례, 사이마다 memoryBarrier).
// 이번 프레임에 그릴 머리 전부를 디스패치 하나로: 작업 묶음의 y = 머리.
#include "hair_data.glsl"

layout(local_size_x = 32) in;         // POINTS 이상(hair_strand 는 묶음 하나 = 가닥 하나)

layout(set = 0, binding = 0, std430) readonly buffer Source { uvec4 source[]; };
layout(set = 1, binding = 0, std430) readonly buffer Heads { HairHead heads[]; };
layout(set = 2, binding = 0, std430) readonly buffer Sim { vec4 state[]; };
layout(set = 3, binding = 0, std430) buffer Points { vec4 result[]; };

uvec4 counts, cells;
void loadHead() {
    counts = heads[gl_WorkGroupID.y].counts;
    cells = heads[gl_WorkGroupID.y].cells;
}

HairRoot loadRoot(uint cell) { return HairRoot(uintBitsToFloat(source[cell]), source[cell + 1u], source[cell + 2u]); }

// 뿌리 r 이 섞는 기준 가닥 여섯의 번호와 무게(16 비트씩). 배열로 풀면 호출마다 임시 배열이 생겨 폰에서 느림.
uint guideOf(HairRoot r, uint i) { return ((i < 2u ? r.guides.x : i < 4u ? r.guides.y : r.guides.z) >> (16u * (i & 1u))) & 0xFFFFu; }
uint weightOf(HairRoot r, uint i) { return ((i < 2u ? r.guides.w : i < 4u ? r.rest.x : r.rest.y) >> (16u * (i & 1u))) & 0xFFFFu; }

// 뿌리 r 의 가닥에서 k 번째 점: 기준 가닥마다 뿌리에서 벗어난 만큼을 무게로 섞음. rest 면 정지 자세. w = 모자 안에서 이어져 온 정도(rest 가 아닐 때만 뜻이 있음).
// 묶인 가닥은 기준 가닥이 모두 같은 번째 마디에서 만나므로, 뿌리가 벗어난 만큼을 그 마디까지 줄여 묶음에 모입니다. 0 까지 줄이면 기준 가닥
// 사이가 비므로 묶음의 굵기에 맞는 만큼(TIED)은 남기고, 묶음을 나와 끝으로 가며 조금 풉니다.
vec4 blendGuides(HairRoot r, uint k, bool rest) {
    uint tied = r.rest.w >> 24u;
    const float TIED = 0.22;
    float loose = 1.0;
    if (tied > 0u) { loose = k < tied ? mix(1.0, TIED, float(k) / float(tied)) : TIED + 0.35 * float(k - tied) / float(SEGMENTS - tied); }
    vec4 sum = vec4(0.0);
    vec3 base = vec3(0.0);
    float total = 0.0;
    for (uint i = 0u; i < 6u; ++i) {
        float w = float(weightOf(r, i));
        uint guide = guideOf(r, i), at = guideCell(counts, cells, guide, 0u);
        sum += w * (rest ? vec4(uintBitsToFloat(source[at + k].xyz), 0.0) : state[simPointCell(cells, guide, k)]);
        base += w * uintBitsToFloat(source[at].xyz);
        total += w;
    }
    total = max(total, 1.0);
    return vec4(sum.xyz / total + (r.root.xyz - base / total) * loose, sum.w / total);
}

// 뿌리 r 에 가장 무거운 기준 가닥의 k 번째 점(뿌리가 벗어난 만큼 옮김). 무게는 뿌리마다 큰 것부터가 아니라서 찾음.
vec3 heaviestGuide(HairRoot r, uint k) {
    uint best = 0u;
    for (uint i = 1u; i < 6u; ++i) { if (weightOf(r, i) > weightOf(r, best)) { best = i; } }
    uint guide = guideOf(r, best);
    return state[simPointCell(cells, guide, k)].xyz + r.root.xyz - uintBitsToFloat(source[guideCell(counts, cells, guide, 0u)].xyz);
}
