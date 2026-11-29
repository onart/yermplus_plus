// 2D 높이장 그림자 주 경로(spec-32 HLc, Shadow2DMode::HORIZON)의 읽기. lighting2d_main.glsl 이 YR_SHADOW_HORIZON(타일 판만)일 때 넣습니다.
// 광원마다 극좌표 아틀라스(shadow2d_scan.comp 가 쓴 칸마다 가림체 (H_b, r_b), 저장 버퍼 세트 2)를 픽셀의 각도·거리에서 2 줄 × 2 칸 읽어 각각 비교한 뒤
// 쌍선형으로 섞습니다(비교 결과 보간, 축 8). 칸은 픽셀 자기 칸과 바로 앞 칸을 빼고(거리 r / 칸 크기 − 2) 봅니다.
//   비교   픽셀에서 본 지평선 각 β_b = atan((H_b − h_p) / (r − r_b)) 과 광원 각 β_L = atan((h_L − h_p − 편향) / r) 를 견줌:
//          가시성 = smoothstep(−α, α, β_L − β_b), α = atan(광원 크기 / 광원까지 거리)(겉보기 반지름, 0 이면 또렷). 가림체 없음(r_b = 0)이나
//          r_b 가 픽셀 거리 이상이면 안 가림. 결정 기록 「HLc 설계 고침」.
//   기록   빛 i 의 배정은 빛 단어 뒤 params.offsets.w + 8i: 시작 칸, 각도 줄 수(0 이면 배정 없음 = 안 가림), 거리 칸 수, 칸 크기(월드),
//          시작 각, 각 간격, 감쌈(점광 1 — 줄을 돌려 읽음), 0. 모두 float 비트.
//   텍스처 판(YR_HORIZON_TEXTURE, HLd fragment 길 — GLES·WebGL·데스크톱 강제): 아틀라스는 RGBA16F 텍스처(칸 c 의 텍셀 (c & 1023, c >> 10),
//          값 (v, r_b, H_b, 0)), 기록은 세트 2 UBO(빛 i 는 records[2i] = (시작 칸, 각도 줄, 거리 칸, 칸 크기), [2i + 1] = (시작 각, 각 간격, 감쌈, 0),
//          빛 번호 LIGHT2D_UNIFORM_MAX 이상은 안 가림)·아틀라스 텍스처 1·점 샘플러 2.
// tests/gpu/hl_shadow_cpu.h 의 Horizon::visibility 와 같은 식입니다.
#ifndef YR_SHADOW2D_HORIZON_GLSL_
#define YR_SHADOW2D_HORIZON_GLSL_

#define YR_SHADOW_HORIZON_BIAS 0.01

#ifdef YR_HORIZON_TEXTURE
#define YR_HORIZON_RECORDS 256
layout(set = 2, binding = 0, std140) uniform HorizonRecords {
    vec4 records[YR_HORIZON_RECORDS * 2];
} horizonRecords;
layout(set = 2, binding = 1) uniform texture2D horizonAtlas;
layout(set = 2, binding = 2) uniform sampler horizonSampler;

vec2 yrHorizonRead(uint c) {
    return texelFetch(sampler2D(horizonAtlas, horizonSampler), ivec2(int(c & 1023u), int(c >> 10u)), 0).zy;   // (H_b, r_b)
}
#else
layout(set = 2, binding = 0, std430) readonly buffer ShadowAtlas2D {
    uint words[];
} shadowAtlas;

vec2 yrHorizonRead(uint c) {
    return unpackHalf2x16(shadowAtlas.words[c]);   // (H_b, r_b)
}
#endif

// 칸 하나의 가시성.
float yrHorizonCell(uint c, vec3 lightPos, vec3 p, float r, float betaL, float alpha) {
    vec2 hr = yrHorizonRead(c);
    if (hr.y <= 0.0 || hr.y >= r) { return 1.0; }
    float betaB = atan((hr.x - p.z) / (r - hr.y));
    return smoothstep(-alpha, alpha, betaL - betaB);
}

float yrShadowHorizon(uint li, YrLight2D light, vec3 p) {
#ifdef YR_HORIZON_TEXTURE
    if (li >= uint(YR_HORIZON_RECORDS)) { return 1.0; }
    vec4 r0 = horizonRecords.records[li * 2u], r1 = horizonRecords.records[li * 2u + 1u];
    float angles = r0.y;
    if (angles < 0.5) { return 1.0; }
    float base = r0.x, dists = r0.z, dr = r0.w, a0 = r1.x, da = r1.y;
    bool wrap = r1.z > 0.5;
#else
    uint rb = params.offsets.w + li * 8u;
    float angles = uintBitsToFloat(lights2d.words[rb + 1u]);
    if (angles < 0.5) { return 1.0; }
    float base = uintBitsToFloat(lights2d.words[rb]);
    float dists = uintBitsToFloat(lights2d.words[rb + 2u]);
    float dr = uintBitsToFloat(lights2d.words[rb + 3u]);
    float a0 = uintBitsToFloat(lights2d.words[rb + 4u]);
    float da = uintBitsToFloat(lights2d.words[rb + 5u]);
    bool wrap = uintBitsToFloat(lights2d.words[rb + 6u]) > 0.5;
#endif

    vec2 dv = p.xy - light.positionRange.xy;
    float r = length(dv);
    float fr = r / dr - 2.0;
    if (fr < 0.0) { return 1.0; }
    float fa = (atan(dv.y, dv.x) - a0) / da - 0.5;
    float betaL = atan((light.positionRange.z - p.z - YR_SHADOW_HORIZON_BIAS) / r);
    vec3 toLight = light.positionRange.xyz - p;
    float alpha = max(atan(light.spot.w / max(length(toLight), 1e-4)), 1e-4);

    int na = int(angles + 0.5), nd = int(dists + 0.5);
    int a = int(floor(fa));
    float wa = fa - float(a);
    int j = int(floor(fr));
    float wj = fr - float(j);
    int a1 = a + 1;
    if (wrap) { a = ((a % na) + na) % na; a1 = ((a1 % na) + na) % na; }
    else { a = clamp(a, 0, na - 1); a1 = clamp(a1, 0, na - 1); }
    int j0 = min(j, nd - 1), j1 = min(j + 1, nd - 1);
    uint b = uint(base + 0.5);
    uint row0 = b + uint(a) * uint(nd), row1 = b + uint(a1) * uint(nd);
    vec3 lp = light.positionRange.xyz;
    float v00 = yrHorizonCell(row0 + uint(j0), lp, p, r, betaL, alpha);
    float v01 = yrHorizonCell(row0 + uint(j1), lp, p, r, betaL, alpha);
    float v10 = yrHorizonCell(row1 + uint(j0), lp, p, r, betaL, alpha);
    float v11 = yrHorizonCell(row1 + uint(j1), lp, p, r, betaL, alpha);
    return mix(mix(v00, v01, wj), mix(v10, v11, wj), wa);
}
#endif
