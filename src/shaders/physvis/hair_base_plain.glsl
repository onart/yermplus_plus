#include "hair_base_surface.glsl"

vec3 baseColor(HairBase h) {
    float light = view.light.w + (1.0 - view.light.w) * max(dot(h.normal, h.toLight) * 0.75 + 0.25, 0.0);
    return mix(view.skinColor.xyz, view.hairColor.xyz * 0.55, h.scalp) * light;
}
