#version 450
// 비틀어 섞기 패스(LineWarpBlend, yr_line_warp_blend.h 머리말 「장」·「섞기」·「칸」). 픽셀마다 장 (uA, vA, uB, vB)(원본 픽셀 연속 좌표)으로
// 원본 둘을 쌍선형 표본하고 섞습니다. 장은 칸 여럿(LineFill 단위 — spec-47b MK1)이고, 덮개 비트(LineWarpCover)가 있으면 켜진 가장 높은
// 비트의 칸(가장 앞 영역), 없으면 바탕 칸(음수면 항등 — 비틀지 않음). 덮개가 있으면 B 무게(MK2 가림 덮개): 고른 칸 s 의 비트가 면 1(A 납작
// 짝 폐선 안)이면 1, 면 2(B 납작)면 0, 아니면 믿음 면 3·4 로 w = t·cB / ((1 − t)·cA + t·cB)(분모 ≤ 1e-4 면 t). 덮개가 없으면 t.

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
    float t = push.params.z;
    float wB = t;
    if (push.slots.w != 0 && slot >= 0) {
        int n = w * push.slots.x;
        uint sb = 1u << uint(slot);
        if ((cover.m[n + i] & sb) != 0u) { wB = 1.0; }
        else if ((cover.m[2 * n + i] & sb) != 0u) { wB = 0.0; }
        else {
            float cA = uintBitsToFloat(cover.m[3 * n + i]);
            float cB = uintBitsToFloat(cover.m[4 * n + i]);
            float den = (1.0 - t) * cA + t * cB;
            wB = den > 1e-4 ? t * cB / den : t;
        }
    }
    outColor = mix(a, b, wB);
}
