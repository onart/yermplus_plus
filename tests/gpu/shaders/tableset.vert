#version 450
// tableset 블록(spec-34 IBd): 인스턴스 속성의 칸 번호 slot 마다 반쪽 격자 칸(4 열 × 2 행, 칸 80 × 150 픽셀, 안쪽 8 픽셀 띄움) 하나에 사각형을
// 그리고 칸 번호와 UV 를 넘깁니다(texturetable.frag·tableset.frag 가 같이 받음). 널 메시 정점 6 개 = 사각형.
// push.place.x 는 패스의 클립 규약 y 부호(Vulkan 은 y 아래), place.y 는 반쪽의 x 시작(픽셀).
layout(location = 0) in uint inSlot;

layout(push_constant) uniform Push { vec4 place; } pc;

layout(location = 0) flat out uint outSlot;
layout(location = 1) out vec2 outUv;

void main() {
    int i = gl_VertexIndex % 6;
    int c = i < 3 ? i : (i == 3 ? 0 : i - 2);   // 모서리 0 1 2 0 2 3
    vec2 uv = vec2((c == 1 || c == 2) ? 1.0 : 0.0, c >= 2 ? 1.0 : 0.0);
    float x0 = pc.place.y + float(inSlot % 4u) * 80.0 + 8.0, y0 = float(inSlot / 4u) * 150.0 + 8.0;
    vec2 px = vec2(x0, y0) + uv * vec2(64.0, 134.0);
    outSlot = inSlot;
    outUv = uv;
    gl_Position = vec4(px.x / 320.0 - 1.0, pc.place.x * (1.0 - px.y / 180.0), 0.0, 1.0);
}
