// 빌트인 lit 의 세트 2 선언: LitMaterial 의 값(정적 UBO)과 텍스처 넷(배열 하나, WebGPU 에서는 도구가 원소마다 바인딩으로 풂) + 샘플러 하나.
// LitMaterial 에 조각 셰이더를 바꿔 줄 때(lit_main.glsl) 이 선언을 그대로 써야 세트 2 가 맞습니다.
#ifndef YR_LIT_MATERIAL_GLSL_
#define YR_LIT_MATERIAL_GLSL_

layout(set = 2, binding = 0, std140) uniform Material {
    vec4 baseColor;         // 선형 RGBA
    vec4 emissive;          // 선형 RGB, 0
    vec4 params;            // 금속도, 거칠기, 법선 배율, 0
} material;
// 0 기본색(sRGB 포맷이면 하드웨어가 선형으로), 1 법선(접선 공간, UNORM), 2 금속도·거칠기(G 거칠기, B 금속도 — glTF), 3 방출(sRGB)
layout(set = 2, binding = 1) uniform texture2D materialTextures[4];
// 관절 행렬(spec-58 AN4, 정점 셰이더 스키닝): R32_FLOAT, 너비 12 × 높이 관절 수 — 관절 j 가 행 j 에 3×4 행 우선 float 열둘. 세트에 정적 UBO 는
// 하나만, 텍스처는 샘플 타입이 같아야 해서 float 텍스처로 둡니다. 스킨 판 정점 셰이더(YR_LIT_SKIN)만 읽고, 다른 판·단계는 세트 레이아웃을
// 맞추려고 선언만 합니다. 스킨 없는 머티리얼은 LitPipeline::identityJoints(1×1)를 묶습니다. 읽기는 texelFetch 만 — 점 샘플러(GL 의 거르지
// 않는 포맷 완전성)와 yr_depth_load(WebGPU 의 unfilterable-float 자리 — r32float).
#pragma yr_depth_load(2, 2)
layout(set = 2, binding = 2) uniform texture2D materialJoints;
layout(set = 2, binding = 3) uniform sampler materialSampler;
layout(set = 2, binding = 4) uniform sampler materialJointSampler;

#endif
