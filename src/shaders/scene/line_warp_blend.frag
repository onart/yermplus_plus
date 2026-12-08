#version 450
// 비틀어 섞기 패스(LineWarpBlend, yr_line_warp_blend.h 머리말 「장」·「섞기」·「칸」). 픽셀마다 장 (uA, vA, uB, vB)(원본 픽셀 연속 좌표)으로
// 원본 둘을 쌍선형 표본하고 t 로 섞습니다. 장은 칸 여럿(LineFill 단위 — spec-47b MK1)이고, 덮개 비트(LineWarpCover)가 있으면 켜진 가장 높은
// 비트의 칸(가장 앞 영역), 없으면 바탕 칸(음수면 항등 — 비틀지 않음).

layout(push_constant) uniform Push {
    vec4 params;   // x·y 쓰지 않음, z = t, w = 장 너비
    ivec4 slots;   // x = 장 높이, y = 바탕 칸(음수 = 항등), z = 칸 수, w = 1 이면 덮개를 읽음
} push;

layout(location = 0) in vec2 inUV;   // 정점 출력과 서명을 맞춤(쓰지 않음)
layout(set = 0, binding = 0) uniform texture2D textureA;
layout(set = 0, binding = 1) uniform texture2D textureB;
layout(set = 0, binding = 2) uniform sampler linearSampler;
layout(set = 1, binding = 0, std430) readonly buffer WarpField {
    vec4 uv[];
} field;
layout(set = 2, binding = 0, std430) readonly buffer WarpCover {
    uint m[];
} cover;
layout(location = 0) out vec4 outColor;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    int w = int(push.params.w + 0.5);
    int i = p.y * w + p.x;
    uint bits = push.slots.w != 0 ? cover.m[i] : 0u;
    int slot = bits != 0u ? findMSB(bits) : push.slots.y;
    slot = min(slot, push.slots.z - 1);
    vec4 f = slot >= 0 ? field.uv[slot * w * push.slots.x + i] : vec4(vec2(p) + 0.5, vec2(p) + 0.5);
    vec2 sizeA = vec2(textureSize(sampler2D(textureA, linearSampler), 0));
    vec2 sizeB = vec2(textureSize(sampler2D(textureB, linearSampler), 0));
    vec4 a = textureLod(sampler2D(textureA, linearSampler), f.xy / sizeA, 0.0);
    vec4 b = textureLod(sampler2D(textureB, linearSampler), f.zw / sizeB, 0.0);
    outColor = mix(a, b, push.params.z);
}
