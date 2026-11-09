// 프로브 보간·섞기(spec-09b RT3a·Q8, yr_probe_gi.h 머리말 "읽는 계약"). probe_layout.glsl(세트 1 프로브 판)을 먼저 넣습니다.
// 값은 irradiance E(n)(들어오는 빛을 법선 n 의 반구에 코사인으로 모은 것, 선형 RGB)입니다. 확산 간접광 = 알베도 × E / π.
//   표면  타일마다 프로브 하나(probeRecords). 픽셀 p(타깃 텍셀 좌표 = gl_FragCoord.xy)의 둘레 넷을 타일 가운데 기준 쌍선형으로 고르고,
//         가중치 = 쌍선형 × 깊이(평면 거리 |dot(X − P, N)| 가 문턱 × 카메라 거리 안에서 1 → 0) × 법선(max(dot(n, N), 0) ^ 지수).
//         프로브 값은 표면 irradiance 아틀라스의 그 프로브 칸((N + 2)² 텍셀, 테두리 1)에서 n 의 팔면체 자리를 하드웨어 쌍선형으로 읽습니다.
//   부피  계단 클립맵. 점이 계단 l 의 가운데에서 (칸 수 / 2 − 1) 칸 안이면 가장 고운 그 계단, 아니면 마지막 계단. 칸 i(고리 주소 i mod 칸 수)의
//         값은 월드 (i + 0.5) × 칸 크기 자리의 값이고 uvw = X / (칸 크기 × 칸 수)(REPEAT)로 하드웨어 삼선형입니다. 칸마다 채널(R·G·B)별
//         텍스처 하나에 (a0, a1) 을 두고 E = max(0, a0 + dot(a1, n)) 입니다(SH L1 을 irradiance 로 접은 꼴).
//   섞기  표면 가중치 합 W 가 문턱 T 이상이면 표면 값 Σ wE / W, 아래면 (Σ wE + (T − W) × 부피) / T(모자란 만큼 부피).
#ifndef YR_PROBE_SAMPLE_GLSL_
#define YR_PROBE_SAMPLE_GLSL_

// 정규화한 방향 → 팔면체 [-1, 1]²(gbuffer.glsl 과 같은 꼴, 아래 반구는 접음).
vec2 yrProbeOctahedral(vec3 n) {
    vec2 p = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
    if (n.z < 0.0) { p = (1.0 - abs(p.yx)) * vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0); }
    return p;
}

// 팔면체 [-1, 1]² → 정규화한 방향(yrProbeOctahedral 의 역).
vec3 yrProbeOctahedralDecode(vec2 p) {
    vec3 n = vec3(p, 1.0 - abs(p.x) - abs(p.y));
    if (n.z < 0.0) { n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0); }
    return normalize(n);
}

#ifndef YR_PROBE_COMPUTE
// 표면 프로브 index 의 방향 n irradiance.
vec3 yrProbeSurfaceValue(uint index, vec3 n) {
    uint cols = probeParams.grid.x;
    float cell = probeParams.atlas.z;
    float dirs = float(probeParams.grid.w);
    vec2 origin = vec2(float(index % cols), float(index / cols)) * cell;
    vec2 texel = origin + 1.0 + (yrProbeOctahedral(n) * 0.5 + 0.5) * dirs;
    return textureLod(sampler2D(probeIrradiance, probeSampler), texel * probeParams.atlas.xy, 0.0).rgb;
}
#endif

// 계단 하나의 부피 값(배열 번호는 상수여야 함 — WGSL).
vec3 yrProbeLevelValue(vec3 uvw, vec3 n, int level) {
    vec4 r, g, b;
    if (level == 0) {
        r = textureLod(sampler3D(probeClipmap[0], probeSampler), uvw, 0.0);
        g = textureLod(sampler3D(probeClipmap[1], probeSampler), uvw, 0.0);
        b = textureLod(sampler3D(probeClipmap[2], probeSampler), uvw, 0.0);
    }
    else if (level == 1) {
        r = textureLod(sampler3D(probeClipmap[3], probeSampler), uvw, 0.0);
        g = textureLod(sampler3D(probeClipmap[4], probeSampler), uvw, 0.0);
        b = textureLod(sampler3D(probeClipmap[5], probeSampler), uvw, 0.0);
    }
    else if (level == 2) {
        r = textureLod(sampler3D(probeClipmap[6], probeSampler), uvw, 0.0);
        g = textureLod(sampler3D(probeClipmap[7], probeSampler), uvw, 0.0);
        b = textureLod(sampler3D(probeClipmap[8], probeSampler), uvw, 0.0);
    }
    else {
        r = textureLod(sampler3D(probeClipmap[9], probeSampler), uvw, 0.0);
        g = textureLod(sampler3D(probeClipmap[10], probeSampler), uvw, 0.0);
        b = textureLod(sampler3D(probeClipmap[11], probeSampler), uvw, 0.0);
    }
    return max(vec3(r.x + dot(r.yzw, n), g.x + dot(g.yzw, n), b.x + dot(b.yzw, n)), vec3(0.0));
}

// 월드 점 world·법선 n 의 부피 irradiance.
vec3 yrProbeVolumeValue(vec3 world, vec3 n) {
    int levels = int(probeParams.blend.w + 0.5);
    float cells = probeParams.clipmapInfo.x;
    int level = levels - 1;
    for (int l = 0; l < YR_PROBE_LEVEL_MAX; ++l) {
        if (l >= levels) { break; }
        vec4 c = probeParams.clipmap[l];
        vec3 d = abs(world - c.xyz);
        if (max(d.x, max(d.y, d.z)) <= (cells * 0.5 - 1.0) * c.w) { level = l; break; }
    }
    vec4 c = probeParams.clipmap[level];
    return yrProbeLevelValue(world / (c.w * cells), n, level);
}

#ifndef YR_PROBE_COMPUTE
// 픽셀 pixel(gl_FragCoord.xy)·월드 점 world·법선 n(정규화)의 irradiance: 표면 프로브 넷 + 모자란 만큼 부피(머리 "섞기").
vec3 yrProbeIrradiance(vec2 pixel, vec3 world, vec3 n) {
    uvec2 grid = probeParams.grid.xy;
    vec2 t = pixel / float(probeParams.grid.z) - 0.5;
    vec2 base = floor(t);
    vec2 f = t - base;
    float viewDistance = max(distance(world, view.cameraPosition.xyz), 1e-3);
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    for (int k = 0; k < 4; ++k) {
        ivec2 tile = ivec2(base) + ivec2(k & 1, k >> 1);
        if (tile.x < 0 || tile.y < 0 || tile.x >= int(grid.x) || tile.y >= int(grid.y)) { continue; }
        uint index = uint(tile.y) * grid.x + uint(tile.x);
        YrProbeRecord r = probeRecords.records[index];
        if (r.positionValid.w < 0.0) { continue; }
        float wb = ((k & 1) != 0 ? f.x : 1.0 - f.x) * ((k >> 1) != 0 ? f.y : 1.0 - f.y);
        float plane = abs(dot(world - r.positionValid.xyz, r.normal.xyz));
        float wd = clamp(1.0 - plane / (probeParams.blend.y * viewDistance), 0.0, 1.0);
        float wn = pow(max(dot(n, r.normal.xyz), 0.0), probeParams.blend.z);
        float w = wb * wd * wn;
        if (w <= 0.0) { continue; }
        sum += w * yrProbeSurfaceValue(index, n);
        weight += w;
    }
    float threshold = probeParams.blend.x;
    if (weight > 0.0 && weight >= threshold) { return sum / weight; }
    if (threshold <= 0.0) { return yrProbeVolumeValue(world, n); }   // 문턱 0 인데 표면 가중치도 0
    return (sum + (threshold - weight) * yrProbeVolumeValue(world, n)) / threshold;
}

#endif

#endif
