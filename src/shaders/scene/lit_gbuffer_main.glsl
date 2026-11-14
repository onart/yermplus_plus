// 빌트인 lit 의 G 버퍼 쓰기 조각 셰이더 main(yr_lit.h 머리말 "G 버퍼", 담기는 gbuffer.glsl). 표면은 lit_surface.glsl 의 yrLitSurface.
// 매크로(넣기 전에 정함): YR_LIT_TONEMAP(TONEMAPPED 판 — 누적 첨부 0 을 쓰지 않고 방출을 첨부 3 GBA 에 담음).
//   YR_GBUFFER_MOTION(모션 판 gbufferMotion, spec-09c RT4a — HDR 만): 첨부 3 이 RGBA16_FLOAT 이고 G·B 에 모션 벡터(lit_motion.glsl), 정점은
//   lit_motion.vert(location 4·5). R 은 같은 금속도·모델 값이라 조명 패스가 그대로 읽습니다.
//   HDR 판은 누적 첨부 0 에 환경광 + 방출을 먼저 씁니다(조명 패스가 빛을 더함). 가림(AO)은 텍스처가 없어 1 입니다.
#include "lit_surface.glsl"
#include "gbuffer.glsl"
#include "lit_lighting.glsl"
#ifdef YR_GBUFFER_MOTION
#ifdef YR_LIT_TONEMAP
#error YR_GBUFFER_MOTION is HDR only
#endif
#include "lit_motion.glsl"
layout(location = 4) in vec4 inCurrentClip;
layout(location = 5) in vec4 inPreviousClip;
#endif

#ifndef YR_LIT_TONEMAP
layout(location = 0) out vec4 outAccumulation;
#endif
layout(location = 1) out vec4 outBaseColor;
layout(location = 2) out vec4 outNormal;
layout(location = 3) out vec4 outMaterial;

void main() {
    YrSurface s = yrLitSurface();
#ifdef YR_LIT_TONEMAP
    outMaterial = vec4(yrGBufferEncodeMetallic(s.metallic, 0u), yrGBufferEncodeEmissive(s.emissive));
#else
    outAccumulation = vec4(yrLitAmbient(s) + s.emissive, 1.0);
#ifdef YR_GBUFFER_MOTION
    outMaterial = vec4(yrGBufferEncodeMetallic(s.metallic, 0u), yrMotionPixels(inCurrentClip, inPreviousClip), 0.0);
#else
    outMaterial = vec4(yrGBufferEncodeMetallic(s.metallic, 0u), 0.0, 0.0, 0.0);
#endif
#endif
    outBaseColor = vec4(s.baseColor, 1.0);
    outNormal = vec4(yrGBufferEncodeNormal(s.normal), s.roughness);
}
