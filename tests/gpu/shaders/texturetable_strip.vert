#version 450
#pragma yr_backends(vulkan, d3d12)
// texturetable 블록(spec-34 IBc): 컴퓨트가 쓴 칸 색(저장 버퍼, 세트 0)을 아래 띠(y 300~360)에 칸마다 상자(80 × 60 픽셀, 안쪽 8 픽셀 띄움)로
// 그립니다. 인스턴스 하나 = 상자 하나(firstInstance 0 이라 gl_InstanceIndex 가 백엔드마다 같음). push.flip.x 는 클립 규약 y 부호.
layout(set = 0, binding = 0, std430) readonly buffer Colors { vec4 c[]; } colors;

layout(push_constant) uniform Push { vec4 flip; } pc;

layout(location = 0) out vec4 outColor;

void main() {
    int i = gl_VertexIndex % 6;
    int c = i < 3 ? i : (i == 3 ? 0 : i - 2);
    vec2 uv = vec2((c == 1 || c == 2) ? 1.0 : 0.0, c >= 2 ? 1.0 : 0.0);
    uint box = uint(gl_InstanceIndex);
    vec2 px = vec2(float(box) * 80.0 + 8.0, 308.0) + uv * vec2(64.0, 44.0);
    outColor = colors.c[box];
    gl_Position = vec4(px.x / 320.0 - 1.0, pc.flip.x * (1.0 - px.y / 180.0), 0.0, 1.0);
}
