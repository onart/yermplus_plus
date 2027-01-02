#version 450
#extension GL_EXT_samplerless_texture_functions : require
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 그리기로 펴는 패스들의 정점(HairDrawSim): 인스턴스 = 이번에 펼 머리 하나, 그 머리의 줄들을 덮는 사각형.
#include "hair_draw.glsl"

layout(push_constant) uniform Push {
    uvec4 build;                      // 가닥 점의 타깃인가(아니면 다발의 것), 타깃 세로, 클립의 y 가 아래인가
} pc;
layout(location = 0) flat out uint vHead;

void main() {
    vHead = headBits(uint(gl_InstanceIndex), HEAD_VARY).z;
    uvec4 counts = headBits(vHead, HEAD_COUNTS), cells = headBits(vHead, HEAD_CELLS_AT);
    uint first = pc.build.x != 0u ? cells.z & 0xFFFFu : cells.z >> 16u;
    uint step = headBits(vHead, HEAD_RUN).z, built = (counts.y + step - 1u) / step;   // 편 가닥끼리 붙여 놓음
    uint rows = pc.build.x != 0u ? (built + STRANDS_ROW - 1u) / STRANDS_ROW : (counts.x + CLUMPS_ROW - 1u) / CLUMPS_ROW;
    float y = float(first + (gl_VertexIndex >= 2 ? rows : 0u)) / float(pc.build.y) * 2.0 - 1.0;
    gl_Position = vec4((gl_VertexIndex & 1) != 0 ? 1.0 : -1.0, pc.build.z != 0u ? y : -y, 0.0, 1.0);
}
