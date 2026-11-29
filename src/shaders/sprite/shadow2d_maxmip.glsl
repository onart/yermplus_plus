// 2D 높이장 그림자 비교 후보(spec-32 HLg, Shadow2DMode::MAX_MIP — 측정 후보)의 읽기. lighting2d_main.glsl 이 YR_SHADOW_MAXMIP(타일 판만)일 때
// 넣습니다(도우미 yrWorldToGbuffer·yrShadowFar 는 shadow2d_reference.glsl).
// 픽셀 p 에서 광원 가운데(점·스폿은 광원 자리, 방향광은 빛 쪽 방향으로 G 버퍼 밖까지 — 기준 판과 같은 끝점)까지의 G 버퍼 직선을 t ∈ [0, 1] 로
// 두고, 자기 텍셀을 빠져나간 곳부터 걷습니다. 칸(단계 ℓ 의 2^ℓ 텍셀 정사각)마다 직선이 그 칸을 지나는 구간 [t, t_e] 의 선 높이 최솟값
// min(z(t), z(t_e)) 과 칸 최댓값 높이를 견줘, 최댓값 > 최솟값 + 편향이면 한 단계 내려가고(단계 0 이면 가림), 아니면 t = t_e 로 건너뛰고 한 단계
// 올라갑니다. 다음 칸은 위치를 다시 재지 않고 빠져나간 축의 정수 칸 번호로 넘깁니다(다른 축은 빠져나간 점의 텍셀을 그 칸 범위로 자름 — 경계에서
// float 로 위치를 다시 재면 같은 칸에 갇힘). 결과는 단계 0 텍셀을 하나씩 걷는 것(DDA — tests/gpu/hl_shadow_cpu.h maxMipVisibility)과 같습니다.
// 가림 0·1(반그림자 없음).
// G 버퍼 밖에 닿으면 안 가림. 걸음 상한 YR_MAXMIP_MAX_ITER 를 넘으면 안 가림.
// 세트 2: 최댓값 밉 저장 버퍼(단계 1 부터, shadow2d_maxmip.comp 배치). 단계 0 은 G 버퍼 높이 텍스처.
#ifndef YR_SHADOW2D_MAXMIP_GLSL_
#define YR_SHADOW2D_MAXMIP_GLSL_

#define YR_MAXMIP_BIAS 0.01
#define YR_MAXMIP_LEVELS 13
#define YR_MAXMIP_MAX_ITER 2048

layout(set = 2, binding = 0, std430) readonly buffer MaxMip2D {
    float heights[];
} maxMip;

// 칸 c(단계 ℓ, 한 변 s 텍셀)가 직선 ga + dg·t 에서 빠져나가는 (t, 축 — 0 x, 1 y).
vec2 yrMaxMipExit(vec2 ga, vec2 dg, ivec2 c, float s) {
    float ex = dg.x > 1e-9 ? (float(c.x + 1) * s - ga.x) / dg.x : dg.x < -1e-9 ? (float(c.x) * s - ga.x) / dg.x : 1e30;
    float ey = dg.y > 1e-9 ? (float(c.y + 1) * s - ga.y) / dg.y : dg.y < -1e-9 ? (float(c.y) * s - ga.y) / dg.y : 1e30;
    return ex <= ey ? vec2(ex, 0.0) : vec2(ey, 1.0);
}

// 단계 ℓ 의 칸 c 를 축 axis 로 빠져나간 다음 단계 0 텍셀(빠져나간 점 t 의 다른 축 텍셀은 c 범위로 자름).
ivec2 yrMaxMipNext(vec2 ga, vec2 dg, ivec2 c, int level, float axis, float t) {
    ivec2 n;
    int lo, hi;
    if (axis < 0.5) {
        n.x = dg.x > 0.0 ? (c.x + 1) << level : (c.x << level) - 1;
        lo = c.y << level; hi = ((c.y + 1) << level) - 1;
        n.y = clamp(int(floor(ga.y + dg.y * t)), lo, hi);
    }
    else {
        n.y = dg.y > 0.0 ? (c.y + 1) << level : (c.y << level) - 1;
        lo = c.x << level; hi = ((c.x + 1) << level) - 1;
        n.x = clamp(int(floor(ga.x + dg.x * t)), lo, hi);
    }
    return n;
}

float yrShadowMaxMip(YrLight2D light, vec3 p, ivec2 size) {
    int type = int(light.directionType.w + 0.5);
    vec3 b = type == 0 ? yrShadowFar(p, -light.directionType.xyz, size) : light.positionRange.xyz;
    vec2 ga = yrWorldToGbuffer(p.xy), gb = yrWorldToGbuffer(b.xy);
    vec2 dg = gb - ga;
    float len = length(dg);
    if (len < 1e-4) { return 1.0; }
    // 단계 크기·시작(단계 1 부터 저장 버퍼).
    int offsets[YR_MAXMIP_LEVELS];
    ivec2 dims[YR_MAXMIP_LEVELS];
    int top = 0, acc = 0;
    dims[0] = size;
    offsets[0] = 0;
    for (int l = 1; l < YR_MAXMIP_LEVELS; ++l) {
        if (max(dims[l - 1].x, dims[l - 1].y) <= 1) { break; }
        dims[l] = (size + ivec2((1 << l) - 1)) >> l;
        offsets[l] = acc;
        acc += dims[l].x * dims[l].y;
        top = l;
    }
    ivec2 c0 = ivec2(floor(ga));   // 지금 텍셀(단계 0)
    vec2 e = yrMaxMipExit(ga, dg, c0, 1.0);   // 자기 텍셀은 뺌
    float t = e.x;
    c0 = yrMaxMipNext(ga, dg, c0, 0, e.y, t);
    int level = 0;
    for (int it = 0; it < YR_MAXMIP_MAX_ITER; ++it) {
        if (t >= 1.0) { return 1.0; }
        if (c0.x < 0 || c0.y < 0 || c0.x >= size.x || c0.y >= size.y) { return 1.0; }   // 띠 밖은 모름 = 안 가림
        ivec2 c = c0 >> level;
        e = yrMaxMipExit(ga, dg, c, float(1 << level));
        float te = min(e.x, 1.0);
        float zmin = min(mix(p.z, b.z, t), mix(p.z, b.z, te));
        float hmax = level == 0 ? texelFetch(sampler2D(gbufferTextures[1], gbufferSampler), c, 0).z
                                : maxMip.heights[offsets[level] + c.y * dims[level].x + c.x];
        if (hmax > zmin + YR_MAXMIP_BIAS) {
            if (level == 0) { return 0.0; }
            --level;
            continue;
        }
        if (e.x >= 1.0) { return 1.0; }
        c0 = yrMaxMipNext(ga, dg, c, level, e.y, e.x);
        t = e.x;
        level = min(level + 1, top);
    }
    return 1.0;
}
#endif
