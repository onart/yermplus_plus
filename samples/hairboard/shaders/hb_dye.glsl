// 응용의 가닥 색(HairMaterial 의 예, --look dye): 끝을 물들이고 다발 몇에 브리지를 넣은 머리. 명암은 색 띠 텍스처로.
//   view.custom0  물들일 색, w = 물이 드는 자리(뿌리 0 ~ 끝 1)
//   view.custom1  x = 브리지를 넣을 다발의 비율
#include "hair_strand_surface.glsl"

layout(set = 2, binding = 0) uniform texture2D rampTexture;
layout(set = 2, binding = 1) uniform sampler rampSampler;

vec3 strandColor(HairStrand h) {
    // 물이 드는 자리를 다발마다 조금 어긋나게.
    float dyed = smoothstep(-0.15, 0.15, h.along - view.custom0.w + 0.2 * (h.clumpRandom - 0.5));
    if (fract(h.clumpRandom * 7.31) < view.custom1.x) { dyed = 1.0; }
    vec3 base = mix(view.hairColor.xyz, view.custom0.xyz, dyed);
    float light = (dot(h.normal, h.toLight) * 0.5 + 0.5) * mix(0.75, 1.0, dot(h.outward, h.toLight) * 0.5 + 0.5);
    light += view.skinColor.w * 0.25 * (h.strandRandom - 0.5) * (1.0 - h.merge);
    // 띠: 색 = 곱할 것, 알파 = 더할 흰빛.
    vec4 ramp = textureLod(sampler2D(rampTexture, rampSampler), vec2(light, 0.5), 0.0);
    return base * ramp.rgb * 1.5 + ramp.a * 0.35;
}
