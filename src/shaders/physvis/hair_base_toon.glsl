#include "hair_base_surface.glsl"

vec3 baseColor(HairBase h) {
    float v = dot(h.normal, h.toLight) * 0.5 + 0.5, soft = max(view.toon.y, 1e-4);
    vec3 skin = view.skinColor.xyz * mix(vec3(0.80, 0.66, 0.68), vec3(1.0), smoothstep(view.toonShadow.w - soft, view.toonShadow.w + soft, v));
    return mix(skin, view.toonShadow.xyz, step(0.5, h.scalp));
}
