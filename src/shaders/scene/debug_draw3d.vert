#version 450
// 3D 디버그 선·삼각형(yr_debug_draw3d.h) 정점 셰이더: 월드 좌표 위치 + RGBA8 색(정규화 → vec4).
// 세트 1 은 unlit 과 같은 앞부분만 선언합니다(yr_scene.h 의 SceneViewData). 세트 3 은 물체 행렬(항목은 항등 — 월드 좌표 그대로).
#include "yr_shader.glsl"

YR_DYNAMIC_UBO(1, 0, View) {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    vec4 cameraPosition;
    vec4 targetSize;
} view;
layout(set = 1, binding = 1) uniform texture2D shadowAtlas;
layout(set = 1, binding = 2) uniform samplerShadow shadowSampler;

YR_DYNAMIC_UBO(3, 0, Instance) {
    mat4 model;
    mat3 normal;
    vec4 user;
} instance;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inColor;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = inColor;
    gl_Position = view.viewProj * (instance.model * vec4(inPosition, 1.0));
}
