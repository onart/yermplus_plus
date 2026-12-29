// 카툰(HairToon): 다발을 덩어리로 본 법선의 밝기를 단계로. 다발·가닥의 색 차는 경계를 다발마다 조금 옮기는 것으로.
#include "hair_strand_surface.glsl"

vec3 strandColor(HairStrand h) {
    vec3 L = h.toLight;
    float wrap = clamp(dot(h.outward, L) * 0.6 + 0.45, 0.08, 1.0), th = dot(h.tangent, normalize(L + h.toEye));
    float apart = view.hairColor.w * (h.clumpRandom - 0.5) + view.skinColor.w * (h.strandRandom - 0.5) * (1.0 - h.merge);
    float v = (dot(h.normal, L) * 0.5 + 0.5) * mix(0.7, 1.0, wrap) + 0.35 * apart;
    float shine = (1.0 - th * th) * smoothstep(0.1, 0.5, wrap) * (1.0 - smoothstep(0.55, 0.75, h.along)) + 0.05 * apart, soft = max(view.toon.y * 0.1, 1e-4);
    return mix(toonTone(v, view.hairColor.xyz), view.toonGloss.xyz, smoothstep(view.toonGloss.w - soft, view.toonGloss.w + soft, shine));
}
