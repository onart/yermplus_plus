#include "hair_base_surface.glsl"

vec3 baseColor(HairBase h) {
    float v = dot(h.normal, h.toLight) * 0.5 + 0.5, soft = max(view.toon.y, 1e-4);
    vec3 skin = view.skinColor.xyz * mix(vec3(0.80, 0.66, 0.68), vec3(1.0), smoothstep(view.toonShadow.w - soft, view.toonShadow.w + soft, v));
    // 덩어리(HairForm::LOCKS)는 사이가 비어도 구멍이 아니라 같은 면으로 보이게 머리카락의 단계 색으로.
    vec3 hair = view.toon.z > 0.5 ? toonTone(v, view.hairColor.xyz) : view.toonShadow.xyz;
    return mix(skin, hair, step(0.5, h.scalp));
}
