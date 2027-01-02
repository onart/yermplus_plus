// 덩어리(HairForm::LOCKS)의 카툰: 큰 그늘은 머리 전체를 매끈한 덩어리로 보고, 덩어리마다 빛을 등진 옆에서 끝으로 갈수록 넓어지는 칼자국 그늘과
// 머리를 두르는 윤기 띠를 넣음. 단계의 색과 문턱은 HairToon 의 것.
#include "hair_strand_surface.glsl"

vec3 strandColor(HairStrand h) {
    vec3 L = h.toLight;
    float soft = max(view.toon.y * 0.1, 1e-4), apart = h.clumpRandom - 0.5, wide = min(abs(h.across), 1.0);
    // 눈 쪽으로 조금 눕힌 법선 — 꼬리처럼 머리 너머에 늘어진 것이 통째로 그늘이 되지 않게.
    float v = dot(normalize(h.outward + 0.6 * h.toEye), L) * 0.5 + 0.5 + 0.35 * view.hairColor.w * apart;
    // 머리 너머로 보이는 안쪽 면은 그늘로.
    v -= 0.4 * smoothstep(0.1, -0.15, dot(h.outward, h.toEye));
    // 빛을 등진 옆(across 의 + 쪽 = tangent × toEye). 빛이 정면이면 덩어리마다 아무 쪽이나.
    float away = clamp(-3.0 * dot(normalize(cross(h.tangent, h.toEye)), L) + 1.5 * apart, -1.0, 1.0);
    float crease = max(h.across * away - mix(0.95, 0.15, smoothstep(0.1, 0.95, h.along)), 0.0);
    float dark = v - 1.1 * crease, bright = v - 0.25 * wide * wide * smoothstep(0.1, 0.35, h.along);   // 정수리는 띠가 잘게 겹쳐 얼룩지므로 한 색으로
    vec3 c = mix(view.toonShadow.xyz, view.hairColor.xyz, smoothstep(view.toonShadow.w - soft, view.toonShadow.w + soft, dark));
    c = mix(c, view.toonLight.xyz, smoothstep(view.toonLight.w - soft, view.toonLight.w + soft, min(bright, dark)));
    // 윤기: 머리 전체를 한 면으로 보고 두르는 띠 하나(덩어리의 방향으로 정하면 조각조각 끊김). 덩어리는 아래 가장자리에 얕은 톱니만 냄.
    // 결은 두피를 따라 곧게 내려간다고 봄. 빛과 눈의 가운데 쪽에서 가장 두껍고 옆으로 갈수록 가늘어져 사라짐.
    vec3 H = normalize(L + h.toEye), n = h.outward, down = vec3(0.0, -1.0, 0.0) + n * n.y;
    // 위에서 보아도 정수리를 도는 고리가 되지 않게 띠의 높이를 막음.
    H = normalize(vec3(H.x, min(H.y, 0.8 * length(H.xz)), H.z));
    float band = sqrt(max(1.0 - view.toonGloss.w, 0.0)), at = dot(down, H) / max(length(down), 1e-3);
    float turn = dot(n.xz, H.xz) / max(length(n.xz) * length(H.xz), 1e-4);
    float most = band * smoothstep(0.3, 1.0, turn) * (at > 0.0 ? 0.75 - 0.25 * wide * wide : 0.45 + (1.0 + apart) * (1.0 - wide) * sqrt(1.0 - wide));
    float shine = smoothstep(-soft, soft, most - abs(at) - 0.02 * band);
    return mix(c, view.toonGloss.xyz, shine * step(view.toonShadow.w, dark));
}
