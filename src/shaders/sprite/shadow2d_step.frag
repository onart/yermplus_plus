#version 450
// 2D 높이장 그림자 fragment 길의 ping-pong 한 걸음(spec-32 HLd, Hillis–Steele): 칸 j(줄 안) ≥ 2^k 이면 2^k 앞 칸과 견줘 기울기가 같거나 작은
// 앞 칸(가까운 쪽)을, 아니면 그대로 씁니다. 걸음 log₂(가장 긴 줄) 번이면 칸마다 줄 시작부터의 누적 최솟값이 됩니다(줄 시작보다 앞은 무한으로 봄).
#include "shadow2d_fragment.glsl"

vec4 yrAtlasCell(uint c) {
    return texelFetch(sampler2D(sourceTexture, sourceSampler), ivec2(int(c & 1023u), int(c >> 10u)), 0);
}

void main() {
    uint c = yrHorizonCellHere();
    vec4 cur = yrAtlasCell(c);
    outCell = cur;
    int job = yrHorizonJob(c);
    if (job < 0) { return; }
    vec4 cells = horizonJobs.jobs[job * 3 + 1];
    uint local = c - uint(cells.x + 0.5);
    uint dists = uint(cells.z + 0.5);
    uint j = local - (local / dists) * dists;
    uint k = uint(push.params.z + 0.5);
    if (j < k) { return; }
    vec4 o = yrAtlasCell(c - k);
    if (o.x <= cur.x) { outCell = o; }
}
