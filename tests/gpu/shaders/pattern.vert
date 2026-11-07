#version 450
// pattern 블록(tests/gpu/block_pattern.cpp): 클립 좌표는 CPU 가 패스의 클립 규약으로 만들어 넣고, 픽셀 좌표(위 행 0)를 넘깁니다.
layout(location = 0) in vec4 inClip;
layout(location = 1) in vec2 inPixel;

layout(location = 0) out vec2 outPixel;

void main() {
    outPixel = inPixel;
    gl_Position = inClip;
}
