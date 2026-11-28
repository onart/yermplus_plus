#version 450
// drawindirect 블록(spec-34 IBa): 메시 정점 + 인스턴스 속성(띠 안 x 밀기, 색 밝기). 인스턴스 데이터는 속성으로 읽으므로 어느 백엔드든
// firstInstance 부터입니다(DrawItem 주석).
layout(location = 0) in vec2 inPos;
layout(location = 1) in vec2 inInstance;   // x 띠 안 밀기(0~1 단위), y 색 밝기

layout(push_constant) uniform Push {
    vec4 color;
    vec4 place;   // x 띠 왼쪽(NDC), y 띠 너비(NDC)
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = vec4(pc.color.rgb * inInstance.y, 1.0);
    gl_Position = vec4(pc.place.x + (inPos.x + inInstance.x) * pc.place.y, inPos.y, 0.0, 1.0);
}
