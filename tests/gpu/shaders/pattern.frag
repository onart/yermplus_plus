#version 450
// 픽셀마다 다른 색(정수 해시). 픽셀 중심 보간 값 x + 0.5 를 내림하므로 백엔드끼리 같은 값이 나옵니다.
layout(location = 0) in vec2 pixel;

layout(location = 0) out vec4 outColor;

void main() {
    uint x = uint(floor(pixel.x)), y = uint(floor(pixel.y));
    uint r = (x * 7u + y * 13u) & 255u;
    uint g = (x ^ (y * 3u)) & 255u;
    uint b = ((x >> 2u) * 29u + (y >> 1u) * 5u) & 255u;
    outColor = vec4(float(r), float(g), float(b), 255.0) / 255.0;
}
