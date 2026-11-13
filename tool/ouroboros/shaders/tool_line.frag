#version 450
// 툴 겹그리기의 선·면 조각 셰이더(tool_line.vert 의 push 그대로).
layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 color;
    vec4 clip;
    vec4 params;
} push;

layout(location = 0) in vec3 inLocal;
layout(location = 0) out vec4 outColor;

void main() {
    if (dot(push.clip.xyz, inLocal) + push.clip.w < 0.0) { discard; }
    outColor = push.color;
}
