#version 450
// 2D 높이장 그림자 fragment 길의 표본 패스(spec-32 HLd): 칸마다 가림체 후보를 씁니다 — shadow2d_scan.comp 의 yrBlockerAt 과 같은 식(표본이 든
// 가까운 텍셀의 높이 H 와 광선이 그 텍셀을 빠져나가는 거리 r_x, 기울기 (h_L − H) / r_x). 띠 밖·작업 밖 칸은 없음.
// 방향광 작업(HLf, jobs[3i + 2].y = 1): 줄 시작점 = 격자 모서리 + (줄 + 0.5)·줄 간격·n, 표본 거리 s_j = j·칸 크기를 d 쪽으로, 값 (0, s_x 상위, H, s_x 나머지).
#include "shadow2d_fragment.glsl"

void main() {
    uint c = yrHorizonCellHere();
    int job = yrHorizonJob(c);
    outCell = vec4(YR_HORIZON_NONE, 0.0, 0.0, 0.0);
    if (job < 0) { return; }
    vec4 light = horizonJobs.jobs[job * 3];
    vec4 cells = horizonJobs.jobs[job * 3 + 1];
    vec4 extra = horizonJobs.jobs[job * 3 + 2];
    bool directional = extra.y > 0.5;
    uint local = c - uint(cells.x + 0.5);
    uint dists = uint(cells.z + 0.5);
    uint row = local / dists, j = local - row * dists;
    vec2 dir, o;
    float r;
    if (directional) {
        dir = extra.zw;
        o = light.xy + vec2(-dir.y, dir.x) * ((float(row) + 0.5) * extra.x);
        r = float(j) * cells.w;
    }
    else {
        float th = light.w + (float(row) + 0.5) * extra.x;
        dir = vec2(cos(th), sin(th));
        o = light.xy;
        r = float(j + 1u) * cells.w;
    }
    vec2 g0 = vec2(horizonJobs.view.x * o.x + horizonJobs.view.z * o.y, horizonJobs.view.y * o.x + horizonJobs.view.w * o.y) + horizonJobs.offset.xy;
    vec2 dg = vec2(horizonJobs.view.x * dir.x + horizonJobs.view.z * dir.y, horizonJobs.view.y * dir.x + horizonJobs.view.w * dir.y);
    vec2 g = g0 + dg * r;
    ivec2 tx = ivec2(floor(g));
    ivec2 size = ivec2(horizonJobs.offset.zw);
    if (tx.x < 0 || tx.y < 0 || tx.x >= size.x || tx.y >= size.y) { return; }
    float h = texelFetch(sampler2D(sourceTexture, sourceSampler), tx, 0).z;
    float ex = dg.x > 1e-9 ? (float(tx.x + 1) - g0.x) / dg.x : dg.x < -1e-9 ? (float(tx.x) - g0.x) / dg.x : 1e30;
    float ey = dg.y > 1e-9 ? (float(tx.y + 1) - g0.y) / dg.y : dg.y < -1e-9 ? (float(tx.y) - g0.y) / dg.y : 1e30;
    float rx = max(min(ex, ey), r);
    if (directional) {
        float hi = yrRoundHalf(rx);
        outCell = vec4(0.0, hi, yrRoundHalf(h), yrRoundHalf(rx - hi));
        return;
    }
    float v = min((light.z - h) / rx, 6.0e4);
    outCell = vec4(yrRoundHalf(v), yrRoundHalf(rx), yrRoundHalf(h), 0.0);
}
