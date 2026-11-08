#version 450
// 정점 색 그대로(알파 투 커버리지는 이 알파로 커버리지를 정함).
layout(location = 0) in vec4 color;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = color;
}
