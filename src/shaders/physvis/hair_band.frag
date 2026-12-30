#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 머리끈의 색(기본).
#include "hair_band_surface.glsl"

vec3 bandColor(HairBand h) {
    return view.bandColor.xyz * (view.light.w + (1.0 - view.light.w) * max(dot(h.normal, h.toLight) * 0.75 + 0.25, 0.0));
}
