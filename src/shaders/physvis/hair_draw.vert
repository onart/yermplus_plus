#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, gles, webgpu)
// 타깃을 다 덮는 삼각형(HairDrawSim). 조각은 gl_FragCoord 의 텍셀로 제 칸을 압니다.
void main() { gl_Position = vec4(vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0, 0.0, 1.0); }
