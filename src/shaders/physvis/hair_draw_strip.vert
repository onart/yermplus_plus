#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 시뮬 상태 타깃에서 가닥마다 마디 몇 칸씩만 덮는 띠(HairDrawSim): 인스턴스 = 한 줄의 가닥. 폰은 조각을 묶음으로 돌려 묶음 안의 가장 긴 되풀이에 모두가
// 묶이므로, 셈할 마디가 아닌 칸은 셰이더 안에서 거르지 않고 아예 따로(hair_draw_copy.frag) 그림.
#include "hair_data.glsl"
#include "hair_texels.glsl"

layout(push_constant) uniform Push {
    uvec4 run;                        // hair_draw_sim.glsl. w 의 16 ~ 23 비트 = 첫 칸, 24 ~ 31 비트 = 마지막 칸
} pc;

void main() {
    uint column = uint(gl_InstanceIndex) * POINTS + ((gl_VertexIndex & 1) == 0 ? pc.run.w >> 16u & 0xFFu : (pc.run.w >> 24u) + 1u);
    gl_Position = vec4(float(column) / float(STATE_GUIDES * POINTS) * 2.0 - 1.0, (gl_VertexIndex & 2) == 0 ? -1.0 : 1.0, 0.0, 1.0);
}
