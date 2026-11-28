#version 450
// drawindirect 블록(spec-34 IBa): 메시 정점(띠 안 x 0~1, y −1~1)을 띠에 놓습니다. push 는 drawindirect_null.vert 와 같음.
layout(location = 0) in vec2 inPos;

layout(push_constant) uniform Push {
    vec4 color;
    vec4 place;   // x 띠 왼쪽(NDC), y 띠 너비(NDC)
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = pc.color;
    gl_Position = vec4(pc.place.x + inPos.x * pc.place.y, inPos.y, 0.0, 1.0);
}
