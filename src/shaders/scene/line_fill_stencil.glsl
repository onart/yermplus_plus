// 선 입력 조화 채우기(LineFill) 스텐실·넘김 무게 읽기. 넣기 전에 `coeff`(vec4 v[]) 버퍼를, YR_LINE_FILL_WEIGHTS 를 정의했으면 `weights`
// (vec4 v[]) 버퍼도 선언합니다. 배치는 line_fill_layout.glsl.

// 수준(시작 base, W×H)의 p 에서 p + (dx, dy) 로의 결합(dx, dy ∈ {−1, 0, 1}, 둘 다 0 아님). 밖이면 0.
float yrLineFillCouple(uint base, int W, int H, ivec2 p, int dx, int dy) {
    ivec2 q = p + ivec2(dx, dy);
    if (q.x < 0 || q.y < 0 || q.x >= W || q.y >= H) { return 0.0; }
    uint i = base + uint(p.y * W + p.x);
    if (dy == 0) { return dx > 0 ? coeff.v[4u * i].x : coeff.v[4u * i].y; }
    if (dx == 0) { return dy > 0 ? coeff.v[4u * i].z : coeff.v[4u * i].w; }
    vec4 k = coeff.v[4u * i + 1u];
    return dy > 0 ? (dx > 0 ? k.x : k.y) : (dx > 0 ? k.z : k.w);
}

#ifdef YR_LINE_FILL_WEIGHTS
// 고운 수준(무게 시작 wbase, W×H)의 q 에서 거친 점 J 의 무게(q 가 밖이거나 J 가 q 의 거친 점 넷이 아니면 0).
float yrLineFillWeight(uint wbase, int W, int H, ivec2 q, ivec2 J) {
    if (q.x < 0 || q.y < 0 || q.x >= W || q.y >= H) { return 0.0; }
    ivec2 d = J - (q >> 1);
    if (d.x < 0 || d.x > 1 || d.y < 0 || d.y > 1) { return 0.0; }
    return weights.v[wbase + uint(q.y * W + q.x)][d.x + 2 * d.y];
}
#endif
