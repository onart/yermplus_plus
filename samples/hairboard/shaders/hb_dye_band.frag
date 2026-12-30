#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 물들인 머리의 머리끈: 물들인 색의 줄무늬.
#include "hair_band_surface.glsl"

vec3 bandColor(HairBand h) {
    float light = view.light.w + (1.0 - view.light.w) * max(dot(h.normal, h.toLight) * 0.75 + 0.25, 0.0);
    return mix(view.custom0.xyz, vec3(0.95), step(0.5, fract(h.normal.y * 3.0))) * light;
}
