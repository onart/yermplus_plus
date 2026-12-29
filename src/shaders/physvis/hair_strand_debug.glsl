// 들여다보기(HairViewMode): 1 = 합침, 2 = 다발, 3 = 뿌리 고도.
#include "hair_strand_surface.glsl"

vec3 strandColor(HairStrand h) {
    if (view.shade.w > 2.5) { return mix(vec3(0.10, 0.25, 0.75), vec3(1.0, 0.85, 0.20), smoothstep(0.35, 1.0, h.rootHeight)); }
    if (view.shade.w > 1.5) { return 0.25 + 0.75 * fract(h.clumpRandom * vec3(7.13, 17.77, 31.31)); }
    return mix(vec3(0.10, 0.25, 0.75), vec3(1.0, 0.55, 0.10), h.merge);
}
