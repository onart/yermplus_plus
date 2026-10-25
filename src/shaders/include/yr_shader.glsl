// 셰이더 공용 include. 원형은 Vulkan GLSL(#version 450, 텍스처·샘플러 분리형)입니다.
//
// 바인딩 번호는 원본에 손으로 씁니다. 도구(yr_shaderc)는 타이트 팩 규칙을 검증만 합니다:
// 세트 안에서 아래 순서로 훑으며 쓰는 타입에만 0, 1, 2, … 를 줍니다(타입당 바인딩 하나, 배열 허용).
//   정적 UBO, 동적 UBO, 결합 샘플러(준고급), 입력 첨부(준고급), 정적 저장 버퍼, 동적 저장 버퍼, 텍스처, 샘플러, 저장 텍스처
// 저장 텍스처(image2D)는 포맷 한정자(rgba8·r8·rg8·rgba16f·r32f)가 있어야 하고, 세트 안에서 포맷·접근(readonly·writeonly)이 하나입니다.
// 그래픽스 단계(정점·조각)는 저장 버퍼·저장 텍스처를 readonly 로만 씁니다.
// 한 세트를 여러 단계가 쓰면 단계마다 그 세트를 똑같이 선언하십시오(공용 include 에 세트 선언을 두는 것을 권합니다).
//
// 동적 UBO·저장 버퍼는 아래 매크로로 선언합니다. 블록 이름에 yr_dyn_ 이 붙고, 도구가 그 이름을 보고 동적으로 굽습니다.
//   YR_DYNAMIC_UBO(1, 0, Object) { mat4 model; } object;
//   readonly YR_DYNAMIC_SSBO(2, 0, Bones) { mat4 bones[]; } bones;
//
// 대상 좁히기: 이 셰이더를 일부 백엔드에만 굽고 싶으면 원본에
//   #pragma yr_backends(vulkan, d3d12)
// 처럼 적습니다. 이름은 vulkan, gl, gles(GLES3·WebGL 공용), d3d11, d3d12, webgpu 입니다.
// 쓰는 기능으로 이미 못 가는 백엔드는 적지 않아도 빠집니다.
//
// push 상수는 128 바이트 이하이고 std140 으로도 같은 배치가 되게 쓰십시오(vec4·mat4·스칼라 4개 묶음 등).
// GL·GLES·WebGL·D3D11·WebGPU 에서는 UBO 로 내려가기 때문입니다.
// WebGPU 에서 push 를 쓰는 셰이더는 세트 3 을 쓰지 못합니다(그룹 3 이 push 자리).

#ifndef YR_SHADER_GLSL_
#define YR_SHADER_GLSL_

#define YR_DYNAMIC_UBO(SET, BINDING, NAME) layout(set = SET, binding = BINDING, std140) uniform yr_dyn_##NAME
#define YR_DYNAMIC_SSBO(SET, BINDING, NAME) layout(set = SET, binding = BINDING, std430) buffer yr_dyn_##NAME

#endif
