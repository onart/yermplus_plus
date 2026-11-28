// 빌트인 SDF 도형 조각 셰이더(scene/yr_shape2d.h): 모양 경계까지의 거리 d(안쪽 음수)를 화면 픽셀 폭 w 로 나눠 덮임을 셉니다.
//   w = |L^-T × n|, n = 모양 틀에서 d 의 기울기 방향(단위). 거리 미분(dFdx·dFdy)을 쓰지 않아 백엔드마다 같은 값이 나옵니다.
//   바깥 덮임 = clamp(0.5 − d / w), 안쪽(채움) 덮임 = clamp(0.5 − (d + 테두리) / w).
//   결과(미리 곱한 알파) = 머티리얼 색 × (채움 × 안쪽 + 테두리 × (바깥 − 안쪽)).
// 나눗셈 없이 씁니다(역수는 정점 셰이더가, 정규화·1/w 는 inversesqrt). 종류 갈래는 인스턴스마다라 비균일이지만 안에 미분·표본이 없습니다.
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

layout(set = 2, binding = 0, std140) uniform ShapeMaterial {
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

layout(location = 0) in vec2 local;
layout(location = 1) flat in vec4 shape;   // (반 크기 — 타원은 그 역수, 모서리 반지름, 테두리 두께)
layout(location = 2) flat in vec4 fill;
layout(location = 3) flat in vec4 stroke;
layout(location = 4) flat in vec4 toPixel;
layout(location = 5) flat in int kind;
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
    float d;
    vec2 n;
    if (kind == 1) {
        // 타원: f / |∇f|, f = |u| − 1, u = p / h(근사, 경계에서 맞음). ∇f = u / (h |u|) 라 v = u / h 로 두면
        // d = (|u| − 1) |u| / |v|, 방향 n = v / |v|. 가운데(|u| = 0)는 방향이 없어 −min(h)(깊이 안쪽).
        vec2 ih = shape.xy;
        vec2 u = local * ih;
        vec2 v = u * ih;
        float lu = sqrt(dot(u, u));
        float rv = inversesqrt(max(dot(v, v), 1e-24));
        d = lu > 1e-6 ? (lu - 1.0) * lu * rv : -1.0 / max(ih.x, ih.y);
        n = lu > 1e-6 ? v * rv : vec2(1.0, 0.0);
    } else {
        // 둥근 사각형(정확).
        float r = shape.z;
        vec2 q = abs(local) - (shape.xy - vec2(r));
        vec2 o = max(q, vec2(0.0));
        float oo = dot(o, o);
        float ro = inversesqrt(max(oo, 1e-24));
        d = oo * ro + min(max(q.x, q.y), 0.0) - r;
        n = oo > 0.0 ? o * ro : (q.x > q.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0));
        n.x = local.x < 0.0 ? -n.x : n.x;
        n.y = local.y < 0.0 ? -n.y : n.y;
    }
    vec2 gp = vec2(toPixel.x * n.x + toPixel.z * n.y, toPixel.y * n.x + toPixel.w * n.y);
    float iw = inversesqrt(max(dot(gp, gp), 1e-12));
    float outer = clamp(0.5 - d * iw, 0.0, 1.0);
    float inner = shape.w > 0.0 ? clamp(0.5 - (d + shape.w) * iw, 0.0, 1.0) : outer;
    vec4 f = fill * material.color;
    vec4 s = stroke * material.color;
    float sa = s.a * (outer - inner);
#ifdef YR_GRADIENT
    vec4 g;
    YR_GRADIENT_COLOR(material, item, g)
    float fa = f.a * g.a * inner;
    outColor = vec4(f.rgb * g.rgb * (f.a * inner) + s.rgb * sa, fa + sa);   // 채움 × 띠(미리 곱한 g: rgb·a 에 이미 g.a)
#else
    float fa = f.a * inner;
    outColor = vec4(f.rgb * fa + s.rgb * sa, fa + sa);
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
