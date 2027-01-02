// 그림체(HairPaint)의 덩어리: 덩어리 하나를 붓질 하나로 칠합니다. 붓결은 덩어리 위의 자리(뿌리에서의 길이, 가로로 벗어난 만큼)에 묶여 있어
// 머리가 움직이거나 보기가 돌아도 화면 위를 미끄러지지 않습니다. 단계의 색과 문턱은 HairToon, 붓질의 세기는 view.lineDepth.yzw(결·색 차·마른 끝).
#include "hair_strand_surface.glsl"

float paintHash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
float paintNoise(vec2 p) {
    vec2 c = floor(p), f = p - c;
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(paintHash(c), paintHash(c + vec2(1.0, 0.0)), f.x), mix(paintHash(c + vec2(0.0, 1.0)), paintHash(c + 1.0), f.x), f.y);
}
// 붓털 자국 0 ~ 1: 가로로 촘촘하고 세로로 길게. 굵은 것과 가는 것을 섞고, 픽셀보다 촘촘해지면 한가운데 값으로.
float bristles(HairStrand h) {
    float x = h.sideways * 19.0 + h.clumpRandom * 97.0, y = h.along * 1.8 + h.clumpRandom * 31.0;
    float fine = h.fine * 19.0;
    return clamp(0.5 + 1.1 * (paintNoise(vec2(x, y)) - 0.5) * clamp(1.6 - 2.0 * fine, 0.0, 1.0)
                 + 0.5 * (paintNoise(vec2(x * 2.7 + 11.0, y * 1.7)) - 0.5) * clamp(1.6 - 5.4 * fine, 0.0, 1.0), 0.0, 1.0);
}

vec3 strandColor(HairStrand h) {
    vec3 L = h.toLight;
    float bristle = bristles(h) - 0.5, apart = h.clumpRandom - 0.5, other = fract(h.clumpRandom * 7.31) - 0.5;
    float soft = 0.02 + view.toon.y, drag = 0.38 * view.lineDepth.y * bristle;
    float v = dot(normalize(h.outward + 0.6 * h.toEye), L) * 0.5 + 0.5 + 0.9 * view.hairColor.w * apart;
    v -= 0.4 * smoothstep(0.1, -0.15, dot(h.outward, h.toEye));
    // 붓을 눌러 그은 쪽 가장자리에 물감이 몰려 어두움.
    float away = clamp(-3.0 * dot(normalize(cross(h.tangent, h.toEye)), L) + 1.5 * apart, -1.0, 1.0);
    // 아래로 갈수록 가라앉게 — 큰 명암이 먼저 읽히도록.
    v += drag - 0.22 * smoothstep(0.25, 1.0, h.along) - 0.4 * max(h.across * away, 0.0) * smoothstep(0.05, 0.7, h.along);
    vec3 base = view.hairColor.xyz, dark = view.toonShadow.xyz;
    // 그늘은 둘로 나누고, 깊은 쪽은 차갑게.
    vec3 c = mix(dark * vec3(0.62, 0.62, 0.78), dark, smoothstep(view.toonShadow.w - 0.26 - soft, view.toonShadow.w - 0.26 + soft, v));
    c = mix(c, base, smoothstep(view.toonShadow.w - soft, view.toonShadow.w + soft, v));
    c = mix(c, view.toonLight.xyz, smoothstep(view.toonLight.w - 0.06 - soft, view.toonLight.w - 0.06 + soft, v));
    // 윤기: 머리를 두르는 띠를 마른 붓으로 — 결이 높은 자리에만 묻음.
    vec3 H = normalize(L + h.toEye), n = h.outward, down = vec3(0.0, -1.0, 0.0) + n * n.y;
    H = normalize(vec3(H.x, min(H.y, 0.8 * length(H.xz)), H.z));
    float at = dot(down, H) / max(length(down), 1e-3) + 0.12 * other, turn = dot(n.xz, H.xz) / max(length(n.xz) * length(H.xz), 1e-4);
    float shine = (1.0 - smoothstep(0.0, 1.0, abs(at) * 5.0)) * smoothstep(0.2, 0.9, turn) + 0.9 * view.lineDepth.y * bristle;
    c = mix(c, view.toonGloss.xyz, smoothstep(0.55, 0.75, shine) * smoothstep(view.toonShadow.w - 0.1, view.toonShadow.w + 0.1, v));
    // 붓질마다 물감이 조금씩 다름: 따뜻한 쪽과 차가운 쪽, 그리고 결을 따라 얇게 묻은 자리.
    c *= 1.0 + view.lineDepth.z * (apart * vec3(0.12, 0.05, -0.06) + other * vec3(0.02, 0.10, 0.26));
    return c * (1.0 + 0.13 * view.lineDepth.y * bristle);
}

#if HAIR_CUT
// 마른 붓: 끝으로 갈수록, 그리고 양옆에서 붓털 사이가 비어 갈라짐.
float strandCut(HairStrand h) {
    float b = bristles(h), end = smoothstep(0.62, 1.0, h.along), rim = smoothstep(0.55, 1.0, abs(h.across)) * smoothstep(0.1, 0.4, h.along);
    // 경계는 한두 픽셀 너비로 — 가까이서 덮는 만큼의 층이 번져 보이지 않게.
    return clamp(0.5 + clamp(0.35 / max(h.fine * 19.0, 1e-4), 2.0, 40.0) * (b + 0.25 - view.lineDepth.w * (0.95 * end + 0.55 * rim)), 0.0, 1.0);
}
#endif
