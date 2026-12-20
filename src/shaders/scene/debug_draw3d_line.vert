#version 450
// 3D 디버그 선(yr_debug_draw3d.h) 정점 셰이더: 선분 하나를 화면 1 픽셀 폭 사각형(삼각형 둘)으로 펼칩니다. LINE_LIST 는 백엔드마다 래스터화
// 규칙이 달라(Vulkan 은 확장 없이 구현 정의) 삼각형으로 그립니다 — 삼각형 규칙(왼쪽 위)은 백엔드 사이에 같음.
// 정점: 자기 끝점·다른 끝점(월드)·색·side(±1, 선의 어느 쪽). 자기 끝점을 선에 수직으로 반 픽셀, 바깥(다른 끝점 반대)으로 반 픽셀 밉니다.
// 다른 끝점이 카메라 뒤(w ≤ 가까운 값)면 그 끝을 w = 가까운 값 자리로 당겨 화면 방향을 셈합니다(자기 끝점이 뒤면 같은 식으로 당김).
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
layout(location = 1) in vec3 inOther;
layout(location = 2) in vec4 inColor;
layout(location = 3) in float inSide;

layout(location = 0) out vec4 outColor;

const float NEAR_W = 1e-4;

void main() {
    outColor = inColor;
    vec4 a = view.viewProj * (instance.model * vec4(inPosition, 1.0));
    vec4 b = view.viewProj * (instance.model * vec4(inOther, 1.0));
    if (a.w < NEAR_W) { a = mix(a, b, (NEAR_W - a.w) / (b.w - a.w)); }
    if (b.w < NEAR_W) { b = mix(b, a, (NEAR_W - b.w) / (a.w - b.w)); }
    vec2 pa = a.xy / a.w * 0.5 * view.targetSize.xy;
    vec2 pb = b.xy / b.w * 0.5 * view.targetSize.xy;
    vec2 d = pb - pa;
    float len = length(d);
    d = len > 1e-6 ? d / len : vec2(1.0, 0.0);
    vec2 off = (vec2(-d.y, d.x) * inSide - d) * 0.5;
    a.xy += off * 2.0 * view.targetSize.zw * a.w;
    gl_Position = a;
}
