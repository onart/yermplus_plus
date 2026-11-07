#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// 빌트인 lit 정점 셰이더의 forward+ 판(세트 1 클러스터 판, 저장 버퍼가 있는 백엔드만). 본문은 lit_vertex.glsl.
#define YR_LIGHT_CLUSTERS
#include "lit_vertex.glsl"
