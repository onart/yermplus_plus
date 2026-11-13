#version 450
// intformat 블록(spec-04r G10c): 픽셀 (x, y)(위 행 0, pattern.vert 가 넘김)마다 정수 타깃 셋에 2^24 를 넘는 값을 씁니다(식은 블록과 같음).
layout(location = 0) in vec2 inPixel;

layout(location = 0) out vec4 outColor;
layout(location = 1) out uint outU;
layout(location = 2) out int outI;
layout(location = 3) out uvec2 outRG;

void main() {
    uint x = uint(inPixel.x), y = uint(inPixel.y);
    outColor = vec4(1.0, 0.0, 0.0, 1.0);
    outU = 0x89ABCDEFu ^ (x | (y << 16));
    outI = -16777217 - int(x * 1000u + y);
    outRG = uvec2(0xFFFFFFFFu - x, 0x01000000u + y * 65536u + x);
}
