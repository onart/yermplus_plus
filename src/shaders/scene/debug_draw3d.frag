#version 450
// 3D 디버그 선·삼각형(yr_debug_draw3d.h) 조각 셰이더: 정점 색 그대로.
layout(location = 0) in vec4 color;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = color;
}
