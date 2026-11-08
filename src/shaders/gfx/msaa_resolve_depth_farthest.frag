#version 450
// 깊이 DepthResolve::FARTHEST(역 Z 라 표본 최소).
#define YR_RESOLVE_PICK(a, b) min(a, b)
#include "msaa_resolve_depth.glsl"
