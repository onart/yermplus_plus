// 헤어 컴퓨트 셋의 공용 자리(hair_sim 뒤에 hair_center → hair_strand → hair_clump 차례, 사이마다 memoryBarrier).
#include "hair_data.glsl"

layout(local_size_x = 64) in;

layout(set = 0, binding = 0, std430) readonly buffer Source { uvec4 source[]; };
layout(set = 1, binding = 0, std430) buffer Result { vec4 result[]; };

layout(push_constant) uniform Push {
    vec4 head;      // 머리 타원체 반지름 xyz, 가닥이 들어가지 못하는 비율 w
    vec4 shape;     // 모음, 모음 지수, 끝 벌어짐, 가닥 반폭
    vec4 merge;     // 합침 세기, 촘촘함 문턱 아래·위, 합친 띠 굵기 배율
    vec4 vary;      // 다발 길이 차, 가닥 길이 차
    uvec4 counts;   // 다발 수, 가닥 수
} pc;

HairRoot loadRoot(uint cell) { return HairRoot(uintBitsToFloat(source[cell]), source[cell + 1u], source[cell + 2u]); }

// 뿌리 r 의 가닥에서 k 번째 점: 기준 가닥마다 뿌리에서 벗어난 만큼을 무게로 섞음. rest 면 정지 자세.
// 묶인 가닥은 기준 가닥이 모두 같은 번째 마디에서 만나므로, 뿌리가 벗어난 만큼을 그 마디까지 줄여 묶음에 모입니다. 0 까지 줄이면 기준 가닥
// 사이가 비므로 묶음의 굵기에 맞는 만큼(TIED)은 남기고, 묶음을 나와 끝으로 가며 조금 풉니다.
vec3 blendGuides(HairRoot r, uint k, bool rest) {
    uint index[6] = uint[6](r.guides.x & 0xFFFFu, r.guides.x >> 16u, r.guides.y & 0xFFFFu, r.guides.y >> 16u, r.guides.z & 0xFFFFu, r.guides.z >> 16u);
    uint weight[6] = uint[6](r.guides.w & 0xFFFFu, r.guides.w >> 16u, r.rest.x & 0xFFFFu, r.rest.x >> 16u, r.rest.y & 0xFFFFu, r.rest.y >> 16u);
    uint tied = r.rest.w >> 24u;
    const float TIED = 0.22;
    float loose = 1.0;
    if (tied > 0u) { loose = k < tied ? mix(1.0, TIED, float(k) / float(tied)) : TIED + 0.35 * float(k - tied) / float(SEGMENTS - tied); }
    vec3 sum = vec3(0.0), base = vec3(0.0);
    float total = 0.0;
    for (int i = 0; i < 6; ++i) {
        float w = float(weight[i]);
        uint at = guideCell(pc.counts, index[i], 0u);
        sum += w * (rest ? uintBitsToFloat(source[at + k].xyz) : result[simPointCell(pc.counts, index[i], k)].xyz);
        base += w * uintBitsToFloat(source[at].xyz);
        total += w;
    }
    total = max(total, 1.0);
    return sum / total + (r.root.xyz - base / total) * loose;
}
