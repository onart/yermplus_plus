// 2D 높이장 그림자 주 경로의 fragment 길(spec-32 HLd, Horizon2DPath::FRAGMENT — GLES·WebGL, 데스크톱 강제) 공용: 표본 패스(shadow2d_seed.frag)와
// ping-pong 한 걸음(shadow2d_step.frag)이 넣습니다. 아틀라스는 RGBA16_FLOAT 2048 폭 텍스처이고 칸 c 의 텍셀은 (c & 2047, c >> 11), 값은
// (기울기 v, 거리 r_b 상위, 높이 H_b, r_b 나머지) — 가림체 없음은 (65504, 0, 0, 0). 방향광(HLf)은 (0, s_b 상위, H_b, s_b 나머지)(s_b = 상위 + 나머지, 둘 다
// 반정밀도로 둥근 값 — 줄 길이 수천에서도 거의 fp32 정밀도), 비교 값은 −(H_b + k·s_b) 를 fp32 로 되살려 씁니다. 칸 배치는 compute 길과 같습니다(빛마다 시작 칸 + 줄 × 거리 칸 + 칸).
// 세트 0: 작업 UBO(머리 view = 월드 → G 버퍼 2×2, offset = (이동 xy, G 버퍼 너비·높이), 작업은 빛 차례·시작 칸 오름차순 — 작업 i 는
// jobs[3i] = (x, y, 높이, 시작 각), [3i + 1] = (시작 칸, 각도 줄, 거리 칸, 칸 크기), [3i + 2] = (각 간격, 0, 시작 거리, 0); 방향광은
// [3i] = (격자 모서리 xy, k, 0), [3i + 2] = (줄 간격, 1, d xy)) · 텍스처 1 · 점 샘플러 2.
// push 는 정점 셰이더(scene/deferred_lighting.vert)와 같은 꼴 하나(GL 은 단계 사이 push 블록 꼴이 같아야 링크됨): params.x = 0(화면 회전),
// y = 작업 수, z = 걸음 2^k(step), w = 0.
#ifndef YR_SHADOW2D_FRAGMENT_GLSL_
#define YR_SHADOW2D_FRAGMENT_GLSL_
#include "yr_shader.glsl"

#define YR_HORIZON_JOBS 256
#define YR_HORIZON_NONE 65504.0

layout(set = 0, binding = 0, std140) uniform HorizonJobs {
    vec4 view;
    vec4 offset;
    vec4 jobs[YR_HORIZON_JOBS * 3];
} horizonJobs;
layout(set = 0, binding = 1) uniform texture2D sourceTexture;   // 표본: G 버퍼 법선·높이, 걸음: 앞 아틀라스
layout(set = 0, binding = 2) uniform sampler sourceSampler;

layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) in vec2 inClip;
layout(location = 0) out vec4 outCell;

// 반정밀도로 정확히 나타나는 값으로 가장 가까운 짝수 반올림(shadow2d_scan.comp 와 같음).
float yrRoundHalf(float x) {
    if (x == 0.0) { return 0.0; }
    int e = int((floatBitsToUint(x) >> 23u) & 255u) - 127;
    float step = exp2(float(max(e, -14) - 10));
    return roundEven(x / step) * step;
}

// 칸 c 의 작업 번호(시작 칸 ≤ c 인 마지막 작업), 없으면 -1.
int yrHorizonJob(uint c) {
    int n = int(push.params.y + 0.5);
    int lo = 0, hi = n - 1, found = -1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        if (uint(horizonJobs.jobs[mid * 3 + 1].x + 0.5) <= c) { found = mid; lo = mid + 1; }
        else { hi = mid - 1; }
    }
    if (found < 0) { return -1; }
    vec4 cells = horizonJobs.jobs[found * 3 + 1];
    uint total = uint(cells.y + 0.5) * uint(cells.z + 0.5);
    return c < uint(cells.x + 0.5) + total ? found : -1;
}

uint yrHorizonCellHere() {
    uvec2 p = uvec2(gl_FragCoord.xy);
    return p.y * 2048u + p.x;
}
// 텍셀 (c & 2047, c >> 11).
ivec2 yrHorizonTexel(uint c) {
    return ivec2(int(c & 2047u), int(c >> 11u));
}
#endif
