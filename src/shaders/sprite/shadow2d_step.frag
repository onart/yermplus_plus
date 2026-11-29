#version 450
// 2D 높이장 그림자 fragment 길의 ping-pong 한 걸음(spec-32 HLd, Hillis–Steele): 칸 j(줄 안) ≥ 2^k 이면 2^k 앞 칸과 견줘 기울기가 같거나 작은
// 앞 칸(가까운 쪽)을, 아니면 그대로 씁니다. 걸음 log₂(가장 긴 줄) 번이면 칸마다 줄 시작부터의 누적 최솟값이 됩니다(줄 시작보다 앞은 무한으로 봄).
// 방향광 작업(HLf)은 기울기 칸 대신 −(H_b + k·(s 상위 + 나머지)) 를 fp32 로 되살려 견줍니다(없음 표시 x ≥ 65000 은 늘 짐).
#include "shadow2d_fragment.glsl"

vec4 yrAtlasCell(uint c) {
    return texelFetch(sampler2D(sourceTexture, sourceSampler), yrHorizonTexel(c), 0);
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
    vec4 extra = horizonJobs.jobs[job * 3 + 2];
    if (extra.y > 0.5) {
        if (o.x >= 65000.0) { return; }
        float kk = horizonJobs.jobs[job * 3].z;
        float vo = -(o.z + kk * (o.y + o.w));
        float vc = -(cur.z + kk * (cur.y + cur.w));
        if (cur.x >= 65000.0 || vo <= vc) { outCell = o; }
        return;
    }
    if (o.x <= cur.x) { outCell = o; }
}
