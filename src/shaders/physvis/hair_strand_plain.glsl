// 기본 음영. 합침이 0 이면 가닥마다의 음영(접선), 1 이면 다발 하나를 둥근 덩어리로 본 음영(법선) — 색 차이도 다발 것만 남음.
#include "hair_strand_surface.glsl"

vec3 strandColor(HairStrand h) {
    vec3 L = h.toLight, H = normalize(L + h.toEye);
    float wrap = clamp(dot(h.outward, L) * 0.6 + 0.45, 0.08, 1.0);
    float tl = dot(h.tangent, L), th = dot(h.tangent, H);
    float strandLight = sqrt(max(1.0 - tl * tl, 0.0)) * wrap;
    float clumpLight = clamp(dot(h.normal, L) * 0.62 + 0.38, 0.05, 1.0) * (0.45 + 0.55 * wrap);
    float gloss = pow(max(1.0 - th * th, 0.0), view.shade.y) * wrap * view.shade.x;
    float nh = clamp(dot(h.normal, H), 0.0, 1.0);
    float tone = 1.0 + view.hairColor.w * (h.clumpRandom - 0.5) + view.skinColor.w * (h.strandRandom - 0.5) * (1.0 - h.merge);
    vec3 c = view.hairColor.xyz * tone * (view.light.w + (1.0 - view.light.w) * mix(strandLight, clumpLight, h.merge)) * clamp(0.6 + h.along * 1.5, 0.0, 1.0);
    return c + vec3(1.0, 0.8, 0.6) * gloss * mix(1.0, 0.7 * nh * nh * nh, h.merge);
}
