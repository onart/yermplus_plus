#version 450
// msaa 블록(tests/gpu/block_msaa.cpp): 클립 좌표는 CPU 가 패스의 클립 규약으로 만들어 넣고, 색(알파 포함)을 넘깁니다.
layout(location = 0) in vec4 inClip;
layout(location = 1) in vec4 inColor;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = inColor;
    gl_Position = inClip;
}
