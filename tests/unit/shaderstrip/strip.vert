#version 450
// shaderstrip 재료(spec-26): 정점 입력·UBO·push 가 있는 정점 셰이더 하나 — 여섯 대상(spirv·glsl·essl·dxbc·dxil·wgsl)이 다 구워짐.
layout(set = 0, binding = 0) uniform Frame { mat4 viewProj; } frame;
layout(push_constant) uniform Push { vec4 tint; } push;
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 uv;
layout(location = 0) out vec2 outUv;
layout(location = 1) out vec4 outTint;
void main() {
    gl_Position = frame.viewProj * vec4(position, 1.0);
    outUv = uv;
    outTint = push.tint;
}
