#version 450
// drawindirect·dispatchindirect 블록(spec-34 IBa): 정점 색 그대로.
layout(location = 0) in vec4 color;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = color;
}
