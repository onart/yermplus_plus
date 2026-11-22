#version 450
// 실험장 중간 버퍼 보기 — 텍스처 하나(spec-27 축 7). 꼴(pc.mode.x):
//   0 색(sRGB 로 인코딩해 보임)  1 채널 하나(mode.y, 회색)  2 깊이(역 Z → 가까움 밝음)  3 팔면체 법선(선행, [-1,1]² xy)
//   4 G 버퍼 법선(첨부 2, gbuffer.glsl)  5 G 버퍼 재질(첨부 3 R 금속도, 회색)  6 HDR 색(x / (1 + x) 로 접어 보임)
#include "gbuffer.glsl"
#include "lab_show_common.glsl"
layout(set = 0, binding = 0) uniform texture2D source;
#pragma yr_depth_load(0, 0)   // 깊이 보기는 깊이 타깃을 받음 — texelFetch 만(WebGPU unfilterable-float)
layout(set = 0, binding = 1) uniform sampler pointSampler;

void main() {
    vec4 t = texelFetch(sampler2D(source, pointSampler), labSourceTexel(), 0);
    vec3 c = vec3(0.0);
    int m = pc.mode.x;
    if (m == 0) { c = labEncode(t.rgb); }
    else if (m == 1) { c = vec3(t[clamp(pc.mode.y, 0, 3)]); }
    else if (m == 2) { c = vec3(labDepthShade(t.r)); }
    else if (m == 3) {
        vec2 p = t.xy;
        vec3 n = vec3(p, 1.0 - abs(p.x) - abs(p.y));
        if (n.z < 0.0) { n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0); }
        c = normalize(n) * 0.5 + 0.5;
    }
    else if (m == 4) { c = yrGBufferDecodeNormal(t.rgb) * 0.5 + 0.5; }
    else if (m == 5) { c = vec3(yrGBufferDecodeMetallic(t.r)); }
    else if (m == 6) { c = labEncode(t.rgb / (1.0 + t.rgb)); }
    outColor = vec4(c, 1.0);
}
