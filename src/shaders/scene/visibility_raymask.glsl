// 가시성 함수의 셋째 구현: 광선 그림자 마스크(spec-09d RTD-a, yr_ray_shadow_mask.h 머리말 "읽는 계약"). 마스크 패스(ray_shadow_mask.comp)가
// 빛 번호마다 구운 비트를 읽고, 광선은 쏘지 않습니다. 넣는 셰이더는 YR_RAY_MASK(세트 1 마스크 판, light_layout.glsl)와 YR_VISIBILITY_CUSTOM 을
// 정합니다(빌트인은 lit_raymask.frag). 빛 번호로 읽으므로 yrVisibility 대신 두 함수입니다:
//   yrRayMaskTaps        픽셀마다 한 번: 마스크 텍셀 넷과 무게(깊이 인식 4탭 업샘플). 배율 1(FULL)이면 그 픽셀의 텍셀 하나.
//                        무게 = 쌍선형 × 깊이(1 − |안내 깊이 − 깊이| / (문턱 × 깊이), 0 아래 자름) × 법선(max(0, 안내 · 법선)^지수).
//                        합이 0 에 가까우면(깊이 끊김 너머만 있음) 깊이·법선이 가장 맞는 탭 하나, 그것도 0 이면 쌍선형이 가장 큰 탭 하나.
//   yrRayMaskVisibility  빛 번호 b 의 가시성(0~1) = Σ 무게 × 비트. 구획 0 의 단어는 탭에 들고, 나머지 구획은 그때 읽습니다.
// 깊이는 뷰 공간 깊이(view.view 의 z), 법선은 조각의 기하 법선(마스크 안내도 깊이·법선 선행의 정점 법선)입니다.
#ifndef YR_VISIBILITY_RAYMASK_GLSL_
#define YR_VISIBILITY_RAYMASK_GLSL_
#include "light_layout.glsl"

// 상대 깊이 문턱(|차| / 깊이)
#ifndef YR_RAY_MASK_DEPTH_THRESHOLD
#define YR_RAY_MASK_DEPTH_THRESHOLD 0.05
#endif
// 법선 무게 지수
#ifndef YR_RAY_MASK_NORMAL_POWER
#define YR_RAY_MASK_NORMAL_POWER 8.0
#endif

struct YrRayMaskTaps {
    uvec4 index;    // 구획 안 단어 번호
    vec4 weight;    // 합 1
    uvec4 first;    // 구획 0 의 단어
};

YrRayMaskTaps yrRayMaskTaps(vec2 fragCoord, vec3 world, vec3 normal) {
    YrRayMaskTaps t;
    uvec2 size = rayMaskParams.mask.xy;
    uint scale = rayMaskParams.mask.z;
    if (scale <= 1u) {
        uvec2 p = min(uvec2(fragCoord), size - 1u);
        uint i = p.y * size.x + p.x;
        t.index = uvec4(i);
        t.weight = vec4(1.0, 0.0, 0.0, 0.0);
        uint w = rayMaskWords.words[i];
        t.first = uvec4(w);
        return t;
    }
    // 대표 픽셀 가운데 = 텍셀 × 배율 + 배율 / 2 + 0.5 → 마스크 텍셀 좌표
    vec2 u = (floor(fragCoord) - float(scale / 2u)) / float(scale);
    vec2 b = floor(u);
    vec2 f = u - b;
    float depth = (view.view * vec4(world, 1.0)).z;
    float total = 0.0;
    float bestFit = 0.0, bestBilinear = -1.0;
    int fitTap = 0, bilinearTap = 0;
    vec4 fit;
    for (int k = 0; k < 4; ++k) {
        ivec2 q = clamp(ivec2(b) + ivec2(k & 1, k >> 1), ivec2(0), ivec2(size) - 1);
        t.index[k] = uint(q.y) * size.x + uint(q.x);
        vec4 g = texelFetch(sampler2D(rayMaskGuide, rayMaskSampler), q, 0);
        float bilinear = ((k & 1) != 0 ? f.x : 1.0 - f.x) * ((k >> 1) != 0 ? f.y : 1.0 - f.y);
        float wd = g.x > 0.0 ? max(0.0, 1.0 - abs(g.x - depth) / (YR_RAY_MASK_DEPTH_THRESHOLD * depth)) : 0.0;
        vec3 gn = vec3(g.yz, 1.0 - abs(g.y) - abs(g.z));
        if (gn.z < 0.0) { gn.xy = (1.0 - abs(gn.yx)) * vec2(gn.x >= 0.0 ? 1.0 : -1.0, gn.y >= 0.0 ? 1.0 : -1.0); }
        float wn = pow(max(dot(normalize(gn), normal), 0.0), YR_RAY_MASK_NORMAL_POWER);
        fit[k] = wd * wn;
        t.weight[k] = bilinear * fit[k];
        total += t.weight[k];
        if (fit[k] > bestFit) { bestFit = fit[k]; fitTap = k; }
        if (bilinear > bestBilinear) { bestBilinear = bilinear; bilinearTap = k; }
    }
    if (total > 1e-4) {
        t.weight /= total;
    }
    else {
        int k = bestFit > 0.0 ? fitTap : bilinearTap;
        t.weight = vec4(k == 0 ? 1.0 : 0.0, k == 1 ? 1.0 : 0.0, k == 2 ? 1.0 : 0.0, k == 3 ? 1.0 : 0.0);
    }
    for (int k = 0; k < 4; ++k) { t.first[k] = rayMaskWords.words[t.index[k]]; }
    return t;
}

float yrRayMaskVisibility(YrRayMaskTaps t, uint number) {
    uint layer = number >> 5u, bit = number & 31u;
    uvec4 w;
    if (layer == 0u) {
        w = t.first;
    }
    else {
        uint base = layer * rayMaskParams.source.z;
        w = uvec4(rayMaskWords.words[base + t.index.x], rayMaskWords.words[base + t.index.y], rayMaskWords.words[base + t.index.z],
                  rayMaskWords.words[base + t.index.w]);
    }
    return dot(t.weight, vec4((w >> uvec4(bit)) & uvec4(1u)));
}

#endif
