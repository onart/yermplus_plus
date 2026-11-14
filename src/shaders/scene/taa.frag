#version 450
// 빌트인 TAA 패스(TemporalAA, yr_temporal.h, spec-09c RT4b Q5) 조각 셰이더. 정점은 tonemap.vert(전체 화면 삼각형)입니다.
// 모든 원본(이번 HDR 색·깊이·모션·기록)은 이 패스 타깃과 같은 크기라 gl_FragCoord 로 바로 읽습니다(행 순서는 백엔드가 맞춤).
//   1. 이웃 3×3: 색의 YCoCg 평균·분산, 역 Z 라 가장 가까운(가장 큰) 깊이의 픽셀 — 그 픽셀의 모션으로 재투영합니다(물체 가장자리가 끌리지 않게).
//   2. 날카롭게 하기(손잡이, 기본 0): 이미 읽은 십자 이웃으로 이번 색에 unsharp 를 겁니다(기록에도 섞임).
//   3. 기록: 지난 픽셀 = 이번 픽셀 + 모션(물리 픽셀, 지난 − 이번). 화면 밖이거나 기록이 없으면 이번 값만. Catmull-Rom 을 쌍선형 다섯 탭으로
//      읽고(음수는 0 으로), YCoCg 에서 평균 ± 표준편차 상자(이번 색을 품게 넓힘)로 상자 가운데 쪽으로 자릅니다(분산 클리핑).
//   4. 섞기: 이번 가중 a(손잡이), 기록 1 − a 에 각각 1 / (1 + 밝기) 를 곱해 반딧불(밝은 한 점)이 기록을 휘젓지 않게 합니다.
// push.params(정점 셰이더와 같은 블록): x·y = 0(정점 셰이더의 뒤집기·회전 — 오프스크린 타깃), z = 이번 가중(음수면 기록 없음, |z| 가 가중),
// w = 날카롭게 하기 + (모션이 G·B 칸(gbufferMotion)이면 2, R·G 칸(깊이 선행)이면 0).

layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) in vec2 inUV;   // 정점 출력과 서명을 맞춤(쓰지 않음)
layout(set = 0, binding = 0) uniform texture2D colorTexture;     // 이번 HDR(표본 1)
layout(set = 0, binding = 1) uniform texture2D depthTexture;     // 깊이(역 Z) — texelFetch 만(WebGPU 는 unfilterable-float 로 묶음)
#pragma yr_depth_load(0, 1)
layout(set = 0, binding = 2) uniform texture2D motionTexture;    // 모션(물리 픽셀, 지난 − 이번)
layout(set = 0, binding = 3) uniform texture2D historyTexture;   // 지난 TAA 결과
layout(set = 0, binding = 4) uniform sampler pointSampler;
layout(set = 0, binding = 5) uniform sampler linearSampler;
layout(location = 0) out vec4 outColor;

vec3 yrToYCoCg(vec3 c) {
    return vec3(dot(c, vec3(0.25, 0.5, 0.25)), dot(c, vec3(0.5, 0.0, -0.5)), dot(c, vec3(-0.25, 0.5, -0.25)));
}

vec3 yrFromYCoCg(vec3 y) {
    return vec3(y.x + y.y - y.z, y.x + y.z, y.x - y.y - y.z);
}

// 기록을 Catmull-Rom 으로(쌍선형 다섯 탭, 모서리 넷은 무게가 작아 뺌). pos 는 물리 픽셀(가운데 = .5).
vec3 yrHistoryCatmullRom(vec2 pos, vec2 size) {
    vec2 inv = 1.0 / size;
    vec2 t1 = floor(pos - 0.5) + 0.5;
    vec2 f = pos - t1;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w12 = w1 + w2;
    vec2 t0 = (t1 - 1.0) * inv;
    vec2 t3 = (t1 + 2.0) * inv;
    vec2 t12 = (t1 + w2 / w12) * inv;
    vec3 sum = vec3(0.0);
    sum += textureLod(sampler2D(historyTexture, linearSampler), vec2(t12.x, t0.y), 0.0).rgb * (w12.x * w0.y);
    sum += textureLod(sampler2D(historyTexture, linearSampler), vec2(t0.x, t12.y), 0.0).rgb * (w0.x * w12.y);
    sum += textureLod(sampler2D(historyTexture, linearSampler), vec2(t12.x, t12.y), 0.0).rgb * (w12.x * w12.y);
    sum += textureLod(sampler2D(historyTexture, linearSampler), vec2(t3.x, t12.y), 0.0).rgb * (w3.x * w12.y);
    sum += textureLod(sampler2D(historyTexture, linearSampler), vec2(t12.x, t3.y), 0.0).rgb * (w12.x * w3.y);
    float wsum = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(sum / wsum, vec3(0.0));
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    ivec2 size = textureSize(sampler2D(colorTexture, pointSampler), 0);
    ivec2 last = size - 1;
    vec3 center = texelFetch(sampler2D(colorTexture, pointSampler), p, 0).rgb;
    vec3 m1 = vec3(0.0), m2 = vec3(0.0), crossSum = vec3(0.0);
    float nearest = texelFetch(sampler2D(depthTexture, pointSampler), p, 0).r;
    ivec2 nearestP = p;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            ivec2 q = clamp(p + ivec2(dx, dy), ivec2(0), last);
            vec3 c = (dx == 0 && dy == 0) ? center : texelFetch(sampler2D(colorTexture, pointSampler), q, 0).rgb;
            vec3 y = yrToYCoCg(c);
            m1 += y;
            m2 += y * y;
            if (dx * dy == 0 && dx + dy != 0) { crossSum += c; }
            float d = texelFetch(sampler2D(depthTexture, pointSampler), q, 0).r;
            if (d > nearest) { nearest = d; nearestP = q; }   // 역 Z: 클수록 가까움(같으면 가운데)
        }
    }
    float flags = push.params.w;
    bool gbufferMotion = flags >= 1.5;
    float sharpen = flags - (gbufferMotion ? 2.0 : 0.0);
    vec3 current = max(center + (center - crossSum * 0.25) * sharpen, vec3(0.0));

    float blend = abs(push.params.z);
    vec4 mv = texelFetch(sampler2D(motionTexture, pointSampler), nearestP, 0);
    vec2 motion = gbufferMotion ? mv.yz : mv.xy;
    vec2 prevPos = gl_FragCoord.xy + motion;
    vec2 fsize = vec2(size);
    bool inside = all(greaterThanEqual(prevPos, vec2(0.0))) && all(lessThanEqual(prevPos, fsize));
    if (push.params.z < 0.0 || !inside) {   // 기록 없음(처음·끊김·크기 바뀜) 또는 화면 밖에서 들어옴: 이번 값만
        outColor = vec4(current, 1.0);
        return;
    }
    vec3 history = yrHistoryCatmullRom(prevPos, fsize);

    vec3 mean = m1 / 9.0;
    vec3 sigma = sqrt(max(m2 / 9.0 - mean * mean, vec3(0.0)));
    // 상자는 이번 색을 늘 품게 넓힘(이웃 중 소수인 픽셀 — 모서리·가장자리 — 의 맞는 기록이 평균 쪽으로 끌리지 않게)
    vec3 cy = yrToYCoCg(current);
    vec3 boxMin = min(mean - sigma, cy), boxMax = max(mean + sigma, cy);
    vec3 hy = yrToYCoCg(history);
    vec3 boxCenter = 0.5 * (boxMax + boxMin);
    vec3 extent = 0.5 * (boxMax - boxMin) + 1e-5;
    vec3 v = hy - boxCenter;
    vec3 a = abs(v / extent);
    float m = max(a.x, max(a.y, a.z));
    if (m > 1.0) { hy = boxCenter + v / m; }
    history = max(yrFromYCoCg(hy), vec3(0.0));

    float wc = blend / (1.0 + yrToYCoCg(current).x);
    float wh = (1.0 - blend) / (1.0 + max(hy.x, 0.0));
    outColor = vec4((current * wc + history * wh) / max(wc + wh, 1e-6), 1.0);
}
