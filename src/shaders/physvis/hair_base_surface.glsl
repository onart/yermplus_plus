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

void main() {
    viewIndex = vHead;
    HairBase h;
    h.direction = normalize(vDirection);
    float height = scalpHeight(h.direction);
#if HAIR_BASE == 1
    // 틀을 나눈 까닭: discard 가 있기만 해도 폰이 그 그리기의 깊이 거르기를 끔.
    if (height < 0.0) { discard; }
    h.scalp = 1.0;
#else
    h.scalp = smoothstep(-0.03, 0.02, height);
#endif
    h.normal = normalize(vNormal);
    h.toLight = view.light.xyz;
    outColor = vec4(encode(baseColor(h)), 1.0);
}
