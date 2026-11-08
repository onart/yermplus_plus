#version 450
// ktx2 블록(tests/gpu/block_ktx2.cpp): 클립 좌표는 CPU 가 패스의 클립 규약으로 만들어 넣고, 사각형 안 uv(0~1, 위 행 0)를 넘깁니다.
layout(location = 0) in vec4 inClip;
layout(location = 1) in vec2 inUv;

layout(location = 0) out vec2 outUv;

void main() {
    outUv = inUv;
    gl_Position = inClip;
}
