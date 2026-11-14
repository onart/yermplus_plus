#version 450
// 빌트인 lit 정점 셰이더의 모션 판(spec-09c RT4a): lit.vert 와 같은 식(gl_Position invariant — 주 패스의 EQUAL 이 맞음)에 이번·지난
// 클립 위치(location 4·5)를 더 냅니다. 모션 선행 종류(depthNormalMotionPrepass·depthSurfaceMotionPrepass)·gbufferMotion 이 씁니다.
#define YR_LIT_MOTION
#include "lit_vertex.glsl"
