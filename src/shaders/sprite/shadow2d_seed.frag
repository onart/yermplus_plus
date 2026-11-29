#version 450
// 2D 높이장 그림자 fragment 길의 표본 패스(spec-32 HLd): 칸마다 가림체 후보를 씁니다 — shadow2d_scan.comp 의 yrBlockerAt 과 같은 식(표본이 든
// 가까운 텍셀의 높이 H 와 광선이 그 텍셀을 빠져나가는 거리 r_x, 기울기 (h_L − H) / r_x). 띠 밖·작업 밖 칸은 없음.
#include "shadow2d_fragment.glsl"

void main() {
    uint c = yrHorizonCellHere();
    int job = yrHorizonJob(c);
    outCell = vec4(YR_HORIZON_NONE, 0.0, 0.0, 0.0);
    if (job < 0) { return; }
    vec4 light = horizonJobs.jobs[job * 3];
    vec4 cells = horizonJobs.jobs[job * 3 + 1];
    float da = horizonJobs.jobs[job * 3 + 2].x;
    uint local = c - uint(cells.x + 0.5);
    uint dists = uint(cells.z + 0.5);
    uint row = local / dists, j = local - row * dists;
    float th = light.w + (float(row) + 0.5) * da;
    vec2 dir = vec2(cos(th), sin(th));
    float r = float(j + 1u) * cells.w;
    vec2 g0 = vec2(horizonJobs.view.x * light.x + horizonJobs.view.z * light.y, horizonJobs.view.y * light.x + horizonJobs.view.w * light.y) + horizonJobs.offset.xy;
    vec2 dg = vec2(horizonJobs.view.x * dir.x + horizonJobs.view.z * dir.y, horizonJobs.view.y * dir.x + horizonJobs.view.w * dir.y);
    vec2 g = g0 + dg * r;
    ivec2 tx = ivec2(floor(g));
    ivec2 size = ivec2(horizonJobs.offset.zw);
    if (tx.x < 0 || tx.y < 0 || tx.x >= size.x || tx.y >= size.y) { return; }
    float h = texelFetch(sampler2D(sourceTexture, sourceSampler), tx, 0).z;
    float ex = dg.x > 1e-9 ? (float(tx.x + 1) - g0.x) / dg.x : dg.x < -1e-9 ? (float(tx.x) - g0.x) / dg.x : 1e30;
    float ey = dg.y > 1e-9 ? (float(tx.y + 1) - g0.y) / dg.y : dg.y < -1e-9 ? (float(tx.y) - g0.y) / dg.y : 1e30;
    float rx = max(min(ex, ey), r);
    float v = min((light.z - h) / rx, 6.0e4);
    outCell = vec4(yrRoundHalf(v), yrRoundHalf(rx), yrRoundHalf(h), 0.0);
}
