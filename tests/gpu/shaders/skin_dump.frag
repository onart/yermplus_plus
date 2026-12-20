#version 450
#pragma yr_backends(vulkan, gl, d3d11, d3d12, webgpu)
// skin 블록(spec-58 AN4): 스키닝 출력 메시(Graphics::meshStorage)의 단어를 왼쪽 위부터 픽셀 하나에 하나씩(RGBA8 = 단어의 바이트 넷 —
// unpackUnorm4x8 이라 바이트로 정확). push x = 단어 수. 그 밖은 검정.
layout(set = 0, binding = 0, std430) readonly buffer Words { uint v[]; } words;
layout(push_constant) uniform Push { uvec4 a; } pc;

layout(location = 0) out vec4 color;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    uint i = uint(p.y) * 640u + uint(p.x);
    color = i < pc.a.x ? unpackUnorm4x8(words.v[i]) : vec4(0.0, 0.0, 0.0, 1.0);
}
