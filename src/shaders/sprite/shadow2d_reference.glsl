// 2D 높이장 그림자의 기준 판(spec-32 HLb, Shadow2DMode::REFERENCE — 시험·디버그 전용). lighting2d_main.glsl 이 YR_SHADOW_REFERENCE 일 때 넣습니다.
// 광원 원판 위 표본점마다 픽셀 → 표본점 직선을 G 버퍼 높이로 촘촘히 더듬어, 선 위의 점보다 높은 칸이 있으면 그 표본은 가려진 것으로 셉니다.
// 가시성 = 가리지 않은 표본 수 / 표본 수(0~1).
//   원판   점광·스폿: 중심 = 광원 자리(높이 포함), 반지름 = 광원 크기(spot.w), 픽셀 → 광원 방향에 수직. 방향광: 빛 쪽 방향 l 둘레의
//          각반지름(spot.w) 원뿔 — 방향 l + tan(각) × 원판 점. 크기 0 이면 표본 하나(가운데).
//   표본   Vogel 나선(i + 0.5)/N 의 제곱근 반지름, 황금각 회전. 픽셀마다 같은 표본(결정적).
//   더듬기 G 버퍼 픽셀 공간에서 걸음 params.shadow.y 텍셀, 양 끝(픽셀·표본점)은 빼고 사이 점만. 방향광은 G 버퍼 밖으로 나갈 때까지.
//          칸 높이 > 선 높이 + YR_SHADOW_REF_BIAS 이면 가림. 높이는 texelFetch(점) — 칸 안은 같은 높이.
// tests/gpu/hl_shadow_cpu.h 의 CPU 판과 같은 식·같은 차례입니다.
#ifndef YR_SHADOW2D_REFERENCE_GLSL_
#define YR_SHADOW2D_REFERENCE_GLSL_

#define YR_SHADOW_REF_BIAS 0.01
#define YR_SHADOW_REF_MAX_STEPS 4096

// 월드 xy → G 버퍼 픽셀(연속 좌표).
vec2 yrWorldToGbuffer(vec2 w) {
    return vec2(params.view.x * w.x + params.view.z * w.y, params.view.y * w.x + params.view.w * w.y) + params.worldToCam.xy + params.gbuffer.xy;
}

// 3D 점 a(픽셀 표면) → b 사이에 높이장이 선을 넘는가.
bool yrShadowRayBlocked(vec3 a, vec3 b, ivec2 size) {
    vec2 ga = yrWorldToGbuffer(a.xy);
    vec2 gb = yrWorldToGbuffer(b.xy);
    float len = length(gb - ga);
    int n = int(ceil(len / max(params.shadow.y, 1e-3)));
    n = min(n, YR_SHADOW_REF_MAX_STEPS);
    for (int i = 1; i < n; ++i) {
        float f = float(i) / float(n);
        vec2 g = mix(ga, gb, f);
        ivec2 t = ivec2(floor(g));
        if (t.x < 0 || t.y < 0 || t.x >= size.x || t.y >= size.y) { return false; }   // 띠 밖은 모름 = 안 가림
        float z = mix(a.z, b.z, f);
        if (texelFetch(sampler2D(gbufferTextures[1], gbufferSampler), t, 0).z > z + YR_SHADOW_REF_BIAS) { return true; }
    }
    return false;
}

// 원판 기저: d 에 수직인 단위 u·v.
void yrShadowBasis(vec3 d, out vec3 u, out vec3 v) {
    vec3 up = abs(d.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    u = normalize(cross(d, up));
    v = cross(d, u);
}

// 방향 l(단위, 빛 쪽)로 점 a 에서 G 버퍼 밖까지 가는 끝점(xy 가 띠 경계를 막 넘는 곳).
vec3 yrShadowFar(vec3 a, vec3 l, ivec2 size) {
    float lxy = length(l.xy);
    if (lxy < 1e-5) { return a; }   // 곧장 위: 가릴 것 없음
    vec2 ga = yrWorldToGbuffer(a.xy);
    vec2 gd = yrWorldToGbuffer(a.xy + l.xy / lxy) - ga;   // 월드 xy 1 단위당 G 버퍼 이동
    float tx = gd.x > 1e-6 ? (float(size.x) - ga.x) / gd.x : gd.x < -1e-6 ? -ga.x / gd.x : 1e9;
    float ty = gd.y > 1e-6 ? (float(size.y) - ga.y) / gd.y : gd.y < -1e-6 ? -ga.y / gd.y : 1e9;
    float t = max(min(tx, ty), 0.0) + 1.0;   // 월드 xy 거리, 경계를 한 칸 넘게
    return a + vec3(l.xy / lxy, l.z / lxy) * t;
}

float yrShadowReference(YrLight2D light, vec3 p, ivec2 size) {
    int type = int(light.directionType.w + 0.5);
    int count = int(params.shadow.x + 0.5);
    float radius = light.spot.w;
    if (radius <= 0.0) { count = 1; }
    vec3 dirC;   // 가운데 방향(점·스폿은 광원 쪽, 방향광은 빛 쪽)
    if (type == 0) { dirC = -light.directionType.xyz; }
    else { dirC = normalize(light.positionRange.xyz - p); }
    vec3 u, v;
    yrShadowBasis(dirC, u, v);
    int lit = 0;
    for (int i = 0; i < count; ++i) {
        float r = count == 1 ? 0.0 : sqrt((float(i) + 0.5) / float(count));
        float th = float(i) * 2.39996323;
        vec2 o = r * vec2(cos(th), sin(th));
        vec3 b;
        if (type == 0) { b = yrShadowFar(p, normalize(dirC + tan(radius) * (o.x * u + o.y * v)), size); }
        else { b = light.positionRange.xyz + radius * (o.x * u + o.y * v); }
        if (!yrShadowRayBlocked(p, b, size)) { ++lit; }
    }
    return float(lit) / float(count);
}
#endif
