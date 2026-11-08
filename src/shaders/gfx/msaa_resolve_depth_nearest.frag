#version 450
// 깊이 DepthResolve::NEAREST(역 Z 라 표본 최대).
#define YR_RESOLVE_PICK(a, b) max(a, b)
#include "msaa_resolve_depth.glsl"
