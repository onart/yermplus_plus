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
layout(set = 2, binding = 2) uniform sampler materialSampler;

#endif
