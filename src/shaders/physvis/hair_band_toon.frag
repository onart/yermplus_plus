#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 머리끈의 색(카툰).
#include "hair_band_surface.glsl"

vec3 bandColor(HairBand h) {
    float v = dot(h.normal, h.toLight) * 0.5 + 0.5, soft = max(view.toon.y, 1e-4);
    return view.bandColor.xyz * mix(0.6, 1.0, smoothstep(view.toonShadow.w - soft, view.toonShadow.w + soft, v));
}
