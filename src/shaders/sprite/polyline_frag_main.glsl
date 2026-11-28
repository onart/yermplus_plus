// 빌트인 폴리라인 조각 셰이더(scene/yr_shape2d.h): 카메라 공간(논리 픽셀)에서 구간 가장자리까지의 거리 d(안쪽 음수)로 덮임
// clamp(0.5 − d) 을 셉니다(픽셀 폭이 1 이라 미분·나눗셈 없음). 이 픽셀이 이 구간에 속하는지는 래스터가 정했습니다(정점 셰이더 머리말).
//   몸통: |c| − h (c = 법선 방향 거리). 평면으로 자르는 끝은 끝선 안팎 모두에서 평면 거리를 max 로 겹칩니다(몸통 사각형이 그 평면
//   안쪽에 통째로 들어 있어 안전하고, 한쪽에서만 겹치면 끝선에서 덮임이 끊김): BUTT max(·, 밖 거리), SQUARE max(·, 밖 − h),
//   BEVEL max(·, 평면 거리). 시작 앞(s < 0)·끝 뒤(s > 길이)만: ROUND |r| − h. MITER 는 그대로(이음 쪽은 이등분선이 자름).
#include "yr_shader.glsl"
#if defined(YR_GRADIENT) || defined(YR_MASK) || defined(YR_LIT)
#include "gradient.glsl"
#endif
#if defined(YR_MASK) || defined(YR_LIT)
#include "mask.glsl"
#endif
#ifdef YR_LIT
#include "lit2d.glsl"
#endif

layout(set = 2, binding = 0, std140) uniform PolylineMaterial {
    vec4 color;
#if defined(YR_GRADIENT) || defined(YR_MASK) || defined(YR_LIT)
    YR_GRADIENT_FIELDS   // 마스크·LIT 판은 그라디언트를 안 써도 칸을 둠(뒤 칸 자리 고정)
#endif
#if defined(YR_MASK) || defined(YR_LIT)
    YR_MASK_FIELDS
#endif
#ifdef YR_LIT
    YR_LIT2D_FIELDS
#endif
} material;
#ifdef YR_MASK
layout(set = 2, binding = 1) uniform texture2D maskTexture;
layout(set = 2, binding = 2) uniform sampler maskSampler;
#endif

layout(location = 0) in vec2 pos;
layout(location = 1) flat in vec4 seg;
layout(location = 2) flat in vec4 seg2;
layout(location = 3) flat in vec4 startPlane;
layout(location = 4) flat in vec4 endPlane;
layout(location = 5) flat in vec4 color;
#ifdef YR_GRADIENT
layout(location = 6) in vec2 item;
#endif
#ifdef YR_MASK
layout(location = 7) in vec2 world;
#endif

#ifndef YR_LIT
layout(location = 0) out vec4 outColor;
#endif

void main() {
    vec2 u = seg.zw;
    vec2 r = pos - seg.xy;
    float s = dot(r, u);
    float c = abs(u.x * r.y - u.y * r.x);
    float h = seg2.y;
    float d = c - h;
    float oS = -s, oE = s - seg2.x;   // 끝점에서 밖으로 간 거리(안쪽 음수)
    vec2 re = r - u * seg2.x;
    if (seg2.z < 0.5) { d = max(d, oS); } else if (seg2.z > 1.5 && seg2.z < 2.5) { d = max(d, oS - h); }   // 시작 BUTT·SQUARE
    else if (seg2.z > 4.5) { d = max(d, dot(r, startPlane.xy) - startPlane.z); }                          // 시작 BEVEL
    if (seg2.w < 0.5) { d = max(d, oE); } else if (seg2.w > 1.5 && seg2.w < 2.5) { d = max(d, oE - h); }   // 끝 BUTT·SQUARE
    else if (seg2.w > 4.5) { d = max(d, dot(re, endPlane.xy) - endPlane.z); }                             // 끝 BEVEL
    if (oS > 0.0 && seg2.z > 0.5 && seg2.z < 1.5) { d = sqrt(dot(r, r)) - h; }      // 시작 ROUND
    if (oE > 0.0 && seg2.w > 0.5 && seg2.w < 1.5) { d = sqrt(dot(re, re)) - h; }    // 끝 ROUND
    float cov = clamp(0.5 - d, 0.0, 1.0);
    vec4 k = color * material.color;
#ifdef YR_GRADIENT
    vec4 g;
    YR_GRADIENT_COLOR(material, item, g)
    outColor = vec4(k.rgb * g.rgb * (k.a * cov), k.a * g.a * cov);
#else
    float a = k.a * cov;
    outColor = vec4(k.rgb * a, a);
#endif
#ifdef YR_MASK
    float mk;
    YR_MASK_VALUE(material, maskTexture, maskSampler, world, mk)
    outColor *= mk;   // 미리 곱한 알파: 색 전체
#endif
#ifdef YR_LIT
    yrLit2DWrite(outColor, true, vec3(0.0, 0.0, 1.0), false, material.litHeight.x, material.litSpecular.xy);   // 도형은 바닥 높이만(법선은 기울기에서)
#endif
}
