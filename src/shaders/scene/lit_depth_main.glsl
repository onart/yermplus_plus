// 빌트인 lit 깊이 선행의 색 타깃 판 main(spec-09c RT4a, yr_lit.h 머리말 "깊이 선행 판"). 매크로(넣기 전에 정함):
//   YR_DEPTH_SURFACE  색 0 RGBA16_FLOAT = (팔면체 법선 xy, 거칠기, 금속도) — 법선은 법선 맵을 적용한 것(lit_surface.glsl). 없으면 색 0 RG16_FLOAT =
//                     정점 법선 팔면체(lit_depth_normal.frag 와 같은 식). 둘 다 xy 는 ProbeNormalEncoding::OCTAHEDRAL 이라 마스크·프로브가 그대로 읽음.
//   YR_DEPTH_MOTION   색 1 RG16_FLOAT = 모션 벡터(lit_motion.glsl). 정점은 lit_motion.vert(location 4·5), 아니면 lit.vert.
// 입력은 정점 출력을 모두 선언하고 읽습니다(D3D12 는 조각 입력 서명이 정점 출력과 레지스터 순서까지 맞아야 PSO 가 만들어짐).
#ifdef YR_DEPTH_SURFACE
#include "lit_surface.glsl"
#else
#include "light_layout.glsl"
layout(location = 0) in vec3 inWorld;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;
#endif
#ifdef YR_DEPTH_MOTION
#include "lit_motion.glsl"
layout(location = 4) in vec4 inCurrentClip;
layout(location = 5) in vec4 inPreviousClip;
layout(location = 1) out vec2 outMotion;
#endif
#ifdef YR_DEPTH_SURFACE
layout(location = 0) out vec4 outSurface;
#else
layout(location = 0) out vec2 outNormal;
#endif

vec2 yrDepthOctahedral(vec3 n) {
    vec2 p = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
    if (n.z < 0.0) { p = (1.0 - abs(p.yx)) * vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0); }
    return p;
}

void main() {
#ifdef YR_DEPTH_SURFACE
    YrSurface s = yrLitSurface();
    outSurface = vec4(yrDepthOctahedral(s.normal), s.roughness, s.metallic);
#else
    vec2 p = yrDepthOctahedral(normalize(inNormal));
    if (inUV.x < -1e30) { p += inWorld.xy + inTangent.xy; }   // 나머지 입력을 지우지 못하게 읽음(닿지 않는 조건)
    outNormal = p;
#endif
#ifdef YR_DEPTH_MOTION
    outMotion = yrMotionPixels(inCurrentClip, inPreviousClip);
#endif
}
