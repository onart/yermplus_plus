#version 450
// 실험장 광선 그림자 마스크 보기(RayShadowMask::maskWords — yr_ray_shadow_mask.h "자원"): 빛 번호 pc.mode.y 의 비트(1 = 빛이 닿음)를
// 흰색·검정으로. words[구획 × (너비 × 높이) + y × 너비 + x], 구획 = 빛 / 32. pc.size.xy = 마스크 크기.
#include "lab_show_common.glsl"
layout(set = 0, binding = 0, std430) readonly buffer Words { uint words[]; } mask;

void main() {
    ivec2 p = labSourceTexel();
    int light = max(pc.mode.y, 0);
    uint w = mask.words[uint(light / 32) * uint(pc.size.x * pc.size.y) + uint(p.y * pc.size.x + p.x)];
    float lit = float((w >> uint(light % 32)) & 1u);
    outColor = vec4(vec3(lit), 1.0);
}
