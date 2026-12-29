// 머리 바탕의 색을 정하는 조각 셰이더의 틀(HairMaterial, 쓰는 법은 hair_strand_surface.glsl). baseColor 하나만 쓰면 됩니다.
// HAIR_BASE 0 = 머리 통째(HairMaterialOptions::head), 1 = 두피만(::scalp, HairView::scalpOnly — 두피 끝 밑은 버림).
#include "hair_view.glsl"

layout(location = 0) in vec3 vDirection;
layout(location = 0) out vec4 outColor;

layout(location = 1) flat in uint vHead;
layout(location = 2) in vec3 vNormal;

/// 머리 바탕의 한 점(머리 좌표).
struct HairBase {
    vec3 direction;         // 머리 한가운데에서 본 쪽(단위)
    vec3 normal, toLight;   // 단위
    float scalp;            // 머리카락이 나는 자리 1, 살 0(가닥 사이가 비어 보이지 않게 머리색으로)
};

vec3 baseColor(HairBase h);

const float SCALP_INSET = 0.065;

void main() {
    viewIndex = vHead;
    HairBase h;
    h.direction = normalize(vDirection);
    // 칠은 두피 끝보다 안쪽에서 — 끝에서는 드물게 난 가닥(HairGroom::scatter)만 살 위에 보여 칠의 경계가 드러나지 않음.
    float height = scalpHeight(h.direction) - SCALP_INSET;
#if HAIR_BASE == 1
    // 틀을 나눈 까닭: discard 가 있기만 해도 폰이 그 그리기의 깊이 거르기를 끔.
    // 여러 샘플이면 끝을 엷게 풀고(alpha to coverage), 하나면 그 가운데에서 자름.
    const float FADE = 0.05;
    float cover = pc.target.w > 0.5 ? smoothstep(-FADE, FADE, height) : step(0.0, height);
    if (cover <= 0.0) { discard; }
    h.scalp = 1.0;
#else
    float cover = 1.0;
    h.scalp = smoothstep(-0.03, 0.02, height);
#endif
    h.normal = normalize(vNormal);
    h.toLight = view.light.xyz;
    outColor = vec4(encode(baseColor(h)), cover);
}
