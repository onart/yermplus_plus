// 2D 높이장 그림자 주 경로(spec-32 HLc, Shadow2DMode::HORIZON)의 읽기. lighting2d_main.glsl 이 YR_SHADOW_HORIZON(타일 판만)일 때 넣습니다.
// 광원마다 극좌표 아틀라스(shadow2d_scan.comp 가 쓴 칸마다 가림체 (H_b, r_b), 저장 버퍼 세트 2)를 픽셀의 각도·거리에서 2 줄 × 2 칸 읽어 각각 비교한 뒤
// 쌍선형으로 섞습니다(비교 결과 보간, 축 8). 칸은 픽셀 자기 칸과 바로 앞 칸을 빼고((거리 r − 시작 거리) / 칸 크기 − 2) 봅니다.
//   비교   픽셀에서 본 지평선 각 β_b = atan((H_b − h_p) / (r − r_b)) 과 광원 각 β_L = atan((h_L − h_p − 편향) / r) 를 견줌:
//          가시성 = smoothstep(−α, α, β_L − β_b), α = atan(광원 크기 / 광원까지 거리)(겉보기 반지름, 0 이면 또렷). 가림체 없음(r_b = 1e30)이나
//          r_b 가 픽셀 거리 이상이면 안 가림. 결정 기록 「HLc 설계 고침」.
//   기록   빛 i 의 배정은 빛 단어 뒤 params.offsets.w + 8i: 시작 칸, 각도 줄 수(0 이면 배정 없음 = 안 가림), 거리 칸 수, 칸 크기(월드),
//          시작 각, 각 간격, 감쌈(한 바퀴 다 있음 1 — 줄을 돌려 읽음), −시작 거리(G 버퍼까지, 0 이하 — 앱 요청 E41). 모두 float 비트. 방향광(HLf)은 시작 칸, 줄 수, 줄당 칸 수, 칸 크기, 격자 모서리 xy,
//          줄 간격, 1.
//   방향광 픽셀을 격자 모서리에서 d(빛이 나아가는 2D 방향)·n(왼쪽 수직)으로 잰 (s_p, l_p) 의 2 줄 × 2 칸(자기 칸과 바로 앞 칸을 빼고
//          s_p / 칸 크기 − 1)을 읽어 가림체 (H_b, s_b) 의 지평선 각 β_b = atan((H_b − h_p − 편향) / (s_p − s_b)) 과 고도각 e 를 견줌:
//          smoothstep(−α, α, e − β_b), α = 각반지름(spot.w). s_b ≥ s_p 이거나 가림체 없음이면 안 가림. 칸 값은 점·스폿과 같은 꼴
//          (compute 길 (H_b, 거리 − 칸의 표본 거리), 텍스처 판 (점·스폿 v·없음 표시, 거리 상위, H_b, 거리 나머지)).
//   텍스처 판(YR_HORIZON_TEXTURE, HLd fragment 길 — GLES·WebGL·데스크톱 강제): 아틀라스는 RGBA16F 텍스처(칸 c 의 텍셀 (c & 2047, c >> 11),
//          값은 위 꼴), 기록은 세트 2 UBO(빛 i 는 records[2i] = (시작 칸, 각도 줄, 거리 칸, 칸 크기), [2i + 1] = (시작 각, 각 간격, 감쌈, −시작 거리),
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

// 칸 c(표본 거리 at)의 가림체 (높이, 거리), 없으면 거리 1e30.
vec2 yrHorizonRead(uint c, float at) {
    vec4 t = texelFetch(sampler2D(horizonAtlas, horizonSampler), ivec2(int(c & 2047u), int(c >> 11u)), 0);
    return t.x >= 65000.0 ? vec2(0.0, 1e30) : vec2(t.z, t.y + t.w);
}
#else
layout(set = 2, binding = 0, std430) readonly buffer ShadowAtlas2D {
    uint words[];
} shadowAtlas;

// 칸 c(표본 거리 at)의 가림체 (높이, 거리), 없으면 거리 1e30.
vec2 yrHorizonRead(uint c, float at) {
    vec2 v = unpackHalf2x16(shadowAtlas.words[c]);   // (높이, 거리 − at)
    return v.y >= 65000.0 ? vec2(0.0, 1e30) : vec2(v.x, at + v.y);
}
#endif

// 칸 하나(표본 거리 rj)의 가시성.
float yrHorizonCell(uint c, float rj, vec3 p, float r, float betaL, float alpha) {
    vec2 hr = yrHorizonRead(c, rj);
    if (!(hr.y < r)) { return 1.0; }
    float betaB = atan((hr.x - p.z) / (r - hr.y));
    return smoothstep(-alpha, alpha, betaL - betaB);
}

// 방향광 칸 하나의 가시성.
float yrHorizonDirectionalCell(uint c, float sj, float sp, float hp, float elevation, float alpha) {
    vec2 hb = yrHorizonRead(c, sj);
    if (!(hb.y < sp)) { return 1.0; }
    float betaB = atan((hb.x - hp - YR_SHADOW_HORIZON_BIAS) / (sp - hb.y));
    return smoothstep(-alpha, alpha, elevation - betaB);
}

// 방향광(회전 격자, HLf). r0 = (시작 칸, 줄 수, 줄당 칸 수, 칸 크기), r1 = (격자 모서리 xy, 줄 간격, 1).
float yrShadowDirectional(vec4 r0, vec4 r1, YrLight2D light, vec3 p) {
    vec3 travel = light.directionType.xyz;
    float lxy = length(travel.xy);
    if (lxy < 1e-6) { return 1.0; }
    vec2 d = travel.xy / lxy;
    vec2 q = p.xy - r1.xy;
    float sp = dot(q, d), lp = dot(q, vec2(-d.y, d.x));
    float dr = r0.w;
    float fr = sp / dr - 1.0;
    if (fr < 0.0) { return 1.0; }
    float fa = lp / r1.z - 0.5;
    float elevation = atan(-travel.z, lxy);
    float alpha = max(light.spot.w, 1e-4);
    int na = int(r0.y + 0.5), nd = int(r0.z + 0.5);
    int a = int(floor(fa));
    float wa = fa - float(a);
    int j = int(floor(fr));
    float wj = fr - float(j);
    int a0 = clamp(a, 0, na - 1), a1 = clamp(a + 1, 0, na - 1);
    int j0 = min(j, nd - 1), j1 = min(j + 1, nd - 1);
    uint b = uint(r0.x + 0.5);
    uint row0 = b + uint(a0) * uint(nd), row1 = b + uint(a1) * uint(nd);
    float s0 = float(j0) * dr, s1 = float(j1) * dr;
    float v00 = yrHorizonDirectionalCell(row0 + uint(j0), s0, sp, p.z, elevation, alpha);
    float v01 = yrHorizonDirectionalCell(row0 + uint(j1), s1, sp, p.z, elevation, alpha);
    float v10 = yrHorizonDirectionalCell(row1 + uint(j0), s0, sp, p.z, elevation, alpha);
    float v11 = yrHorizonDirectionalCell(row1 + uint(j1), s1, sp, p.z, elevation, alpha);
    return mix(mix(v00, v01, wj), mix(v10, v11, wj), wa);
}

float yrShadowHorizon(uint li, YrLight2D light, vec3 p) {
#ifdef YR_HORIZON_TEXTURE
    if (li >= uint(YR_HORIZON_RECORDS)) { return 1.0; }
    vec4 r0 = horizonRecords.records[li * 2u], r1 = horizonRecords.records[li * 2u + 1u];
    float angles = r0.y;
    if (angles < 0.5) { return 1.0; }
    if (r1.w > 0.5) { return yrShadowDirectional(r0, r1, light, p); }
    float base = r0.x, dists = r0.z, dr = r0.w, a0 = r1.x, da = r1.y;
    bool wrap = r1.z > 0.5;
    float start = -r1.w;
#else
    uint rb = params.offsets.w + li * 8u;
    float angles = uintBitsToFloat(lights2d.words[rb + 1u]);
    if (angles < 0.5) { return 1.0; }
    if (uintBitsToFloat(lights2d.words[rb + 7u]) > 0.5) {
        vec4 r0 = uintBitsToFloat(uvec4(lights2d.words[rb], lights2d.words[rb + 1u], lights2d.words[rb + 2u], lights2d.words[rb + 3u]));
        vec4 r1 = uintBitsToFloat(uvec4(lights2d.words[rb + 4u], lights2d.words[rb + 5u], lights2d.words[rb + 6u], lights2d.words[rb + 7u]));
        return yrShadowDirectional(r0, r1, light, p);
    }
    float base = uintBitsToFloat(lights2d.words[rb]);
    float dists = uintBitsToFloat(lights2d.words[rb + 2u]);
    float dr = uintBitsToFloat(lights2d.words[rb + 3u]);
    float a0 = uintBitsToFloat(lights2d.words[rb + 4u]);
    float da = uintBitsToFloat(lights2d.words[rb + 5u]);
    bool wrap = uintBitsToFloat(lights2d.words[rb + 6u]) > 0.5;
    float start = -uintBitsToFloat(lights2d.words[rb + 7u]);
#endif

    vec2 dv = p.xy - light.positionRange.xy;
    float r = length(dv);
    float fr = (r - start) / dr - 2.0;
    if (fr < 0.0) { return 1.0; }
    float fa = (atan(dv.y, dv.x) - a0) / da - 0.5;
    if (!wrap) {   // 각 구간의 가운데에서 잰 각(±π 로 감음) — 구간이 ±π 를 넘어도 이어짐
        float t = atan(dv.y, dv.x) - (a0 + 0.5 * angles * da);
        t -= 6.28318531 * floor(t / 6.28318531 + 0.5);
        fa = t / da + 0.5 * angles - 0.5;
    }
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
    float d0 = start + float(j0 + 1) * dr, d1 = start + float(j1 + 1) * dr;
    float v00 = yrHorizonCell(row0 + uint(j0), d0, p, r, betaL, alpha);
    float v01 = yrHorizonCell(row0 + uint(j1), d1, p, r, betaL, alpha);
    float v10 = yrHorizonCell(row1 + uint(j0), d0, p, r, betaL, alpha);
    float v11 = yrHorizonCell(row1 + uint(j1), d1, p, r, betaL, alpha);
    return mix(mix(v00, v01, wj), mix(v10, v11, wj), wa);
}
#endif
