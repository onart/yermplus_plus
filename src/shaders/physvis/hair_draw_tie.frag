#version 450
#extension GL_EXT_samplerless_texture_functions : require
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 그리기로 도는 시뮬의 묶음 자리: 조각 하나 = 묶음 하나. 이어진 마디에서 제 몫의 자리를 뺀 것의 평균(hair_sim.glsl 의 addToTie).
#include "hair_draw.glsl"

layout(push_constant) uniform Push {
    uvec4 run;                        // hair_draw_sim.glsl
} pc;
layout(location = 0) out uvec4 outTie;

void main() {
    uint tie = uint(gl_FragCoord.x), head = uint(gl_FragCoord.y);
    outTie = uvec4(0u);
    uvec4 counts = headBits(head, HEAD_COUNTS), cells = headBits(head, HEAD_CELLS_AT);
    if (tie >= counts.w) { return; }
    vec3 center = uintBitsToFloat(sourceAt(tieCell(counts, cells, tie)).xyz), sum = vec3(0.0);
    float members = 0.0;
    for (uint g = 0u; g < counts.z; ++g) {
        uint rest = guideCell(counts, cells, g, 0u), link = sourceAt(rest).w, k = link & 0xFFu;
        if (k == 0u || (link >> 8u) != tie + 1u) { continue; }
        sum += uintBitsToFloat(texelFetch(placeTexture, stateTexel(head * pc.run.z + g, k), 0).xyz) - (uintBitsToFloat(sourceAt(rest + k).xyz) - center);
        members += 1.0;
    }
    outTie = floatBitsToUint(vec4(members > 0.0 ? sum / members : center, members));
}
