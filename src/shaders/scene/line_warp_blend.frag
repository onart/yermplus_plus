#version 450
// 비틀어 섞기 패스(LineWarpBlend, yr_line_warp_blend.h 머리말 「장」·「섞기」). 픽셀마다 장 (uA, vA, uB, vB)(원본 픽셀 연속 좌표)으로 원본 둘을
// 쌍선형 표본하고 t 로 섞습니다.

layout(push_constant) uniform Push {
    vec4 params;   // x·y: 정점 셰이더(tonemap.vert)의 뒤집기·회전(0), z = t, w = 장 너비
} push;

layout(location = 0) in vec2 inUV;   // 정점 출력과 서명을 맞춤(쓰지 않음)
layout(set = 0, binding = 0) uniform texture2D textureA;
layout(set = 0, binding = 1) uniform texture2D textureB;
layout(set = 0, binding = 2) uniform sampler linearSampler;
layout(set = 1, binding = 0, std430) readonly buffer WarpField {
    vec4 uv[];
} field;
layout(location = 0) out vec4 outColor;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    int w = int(push.params.w + 0.5);
    vec4 f = field.uv[p.y * w + p.x];
    vec2 sizeA = vec2(textureSize(sampler2D(textureA, linearSampler), 0));
    vec2 sizeB = vec2(textureSize(sampler2D(textureB, linearSampler), 0));
    vec4 a = textureLod(sampler2D(textureA, linearSampler), f.xy / sizeA, 0.0);
    vec4 b = textureLod(sampler2D(textureB, linearSampler), f.zw / sizeB, 0.0);
    outColor = mix(a, b, push.params.z);
}
