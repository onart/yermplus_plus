// 머리끈의 색을 정하는 조각 셰이더의 틀(HairMaterial, 쓰는 법은 hair_strand_surface.glsl). bandColor 하나만 쓰면 됩니다.
#include "hair_view.glsl"

layout(location = 0) in vec3 vNormal;
layout(location = 0) out vec4 outColor;

layout(location = 1) flat in uint vHead;

/// 머리끈의 한 점(머리 좌표, 단위).
struct HairBand {
    vec3 normal, toLight;
};

vec3 bandColor(HairBand h);

void main() {
    viewIndex = vHead;
    outColor = vec4(encode(bandColor(HairBand(normalize(vNormal), view.light.xyz))), 1.0);
}
