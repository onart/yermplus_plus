// 가닥 띠의 색. 합침 m 이 0 이면 가닥마다의 음영(접선), 1 이면 다발 하나를 둥근 덩어리로 본 음영(다발 단면의 법선) — 색 차이도 다발 것만 남음.
#include "hair_view.glsl"

layout(location = 0) in vec3 vPosition;
layout(location = 1) in vec3 vTangent;
layout(location = 2) in vec3 vOffset;
layout(location = 3) in vec4 vVary;
layout(location = 4) in vec3 vCover;
layout(location = 0) out vec4 outColor;

layout(location = 5) flat in uint vHead;

void main() {
    viewIndex = vHead;
#if HAIR_SIDE
    if (pc.draw.w == 1u ? vCover.z <= 1e-4 : vCover.z > 1e-4) { discard; }
#endif
    float s = vVary.x, m = vVary.y;
    vec3 L = view.light.xyz, V = normalize(view.eye.xyz - vPosition), H = normalize(L + V), T = normalize(vTangent);
    vec3 outward = normalize(vPosition / (view.headRadii.xyz * view.headRadii.xyz));
    // 다발 단면의 법선: 뿌리 쪽은 두피를 따르고 아래로 갈수록 둥글게.
    vec3 n = outward * 0.55 + vOffset * (1.1 * view.shade.z * smoothstep(0.05, 0.45, s));
    n -= T * dot(n, T);
    n /= max(length(n), 1e-4);
    float wrap = clamp(dot(outward, L) * 0.6 + 0.45, 0.08, 1.0);
    float tl = dot(T, L), th = dot(T, H);
    float strandLight = sqrt(max(1.0 - tl * tl, 0.0)) * wrap;
    float clumpLight = clamp(dot(n, L) * 0.62 + 0.38, 0.05, 1.0) * (0.45 + 0.55 * wrap);
    float gloss = pow(max(1.0 - th * th, 0.0), view.shade.y) * wrap * view.shade.x;
    float nh = clamp(dot(n, H), 0.0, 1.0);
    float tone = 1.0 + view.hairColor.w * (vVary.z - 0.5) + view.skinColor.w * (vVary.w - 0.5) * (1.0 - m);
    vec3 c = view.hairColor.xyz * tone * (view.light.w + (1.0 - view.light.w) * mix(strandLight, clumpLight, m)) * clamp(0.6 + s * 1.5, 0.0, 1.0);
    c += vec3(1.0, 0.8, 0.6) * gloss * mix(1.0, 0.7 * nh * nh * nh, m);
    if (view.toon.x > 0.5) {
        // 카툰: 다발을 덩어리로 본 법선의 밝기를 단계로. 다발·가닥의 색 차는 경계를 다발마다 조금 옮기는 것으로.
        float apart = view.hairColor.w * (vVary.z - 0.5) + view.skinColor.w * (vVary.w - 0.5) * (1.0 - m);
        float v = (dot(n, L) * 0.5 + 0.5) * mix(0.7, 1.0, wrap) + 0.35 * apart;
        c = toonTone(v, view.hairColor.xyz);
        float shine = (1.0 - th * th) * smoothstep(0.1, 0.5, wrap) * (1.0 - smoothstep(0.55, 0.75, s)) + 0.05 * apart, soft = max(view.toon.y * 0.1, 1e-4);
        c = mix(c, view.toonGloss.xyz, smoothstep(view.toonGloss.w - soft, view.toonGloss.w + soft, shine));
    }
    if (view.shade.w > 2.5) { c = mix(vec3(0.10, 0.25, 0.75), vec3(1.0, 0.85, 0.20), smoothstep(0.35, 1.0, vCover.y)); }
    else if (view.shade.w > 1.5) { c = 0.25 + 0.75 * fract(vVary.z * vec3(7.13, 17.77, 31.31)); }
    else if (view.shade.w > 0.5) { c = mix(vec3(0.10, 0.25, 0.75), vec3(1.0, 0.55, 0.10), m); }
    outColor = vec4(encode(c), pc.target.w > 0.5 ? vCover.x : 1.0);
}
