// 2D 이펙트 조각 셰이더의 몸(effect2d*.frag 가 나눠 씀): 텍스처 × 머티리얼 색 × 파티클 색을 미리 곱한 알파로 냅니다(블렌드는
// AlphaBlend::pma 하나). 더하기 정도 k 는 바탕을 가리는 알파만 (1 − k) 배로 줄입니다: 0 이면 보통, 1 이면 바탕 + 색.
//   YR_FLIPBOOK  지금 컷과 다음 컷을 비율대로 섞음. 둘을 움직임 텍스처(시트와 같은 배치)의 방향으로 밀어 맞춥니다.
//   YR_FLOW      컷 안의 uv 를 흐름 텍스처 방향으로 계속 밀며, 위상이 반 어긋난 둘을 섞음. FLIPBOOK 과 함께 쓰지 않습니다.
//   YR_DISSOLVE  잡음이 문턱보다 작은 곳부터 사라짐.
// 방향 텍스처의 부호: rg 의 바이트 128 이 0, 1·255 가 ∓1(x 오른쪽, y 아래).
#include "yr_shader.glsl"

layout(set = 2, binding = 0, std140) uniform EffectMaterial {
    vec4 color;       // 곱하지 않은 알파
    vec4 params;      // (텍스처가 미리 곱한 알파면 1, 알파만 쓰면 2, 미는 세기(컷 크기의 비율) — 흐름이 없으면 띠의 uv 인지, 흐름 텍스처의 되풀이 수, 파티클마다 다른 자리를 읽으면 1)
    vec4 dissolve;    // (잡음의 되풀이 수, 부드러운 폭, 테두리 폭, 파티클마다 다른 자리를 읽으면 1)
    vec4 edgeColor;   // 테두리 색, a 는 섞는 정도
} material;
// 바인딩은 텍스처 다음 샘플러(빈 번호 없이).
layout(set = 2, binding = 1) uniform texture2D colorTexture;
#if (defined(YR_FLIPBOOK) || defined(YR_FLOW)) && defined(YR_DISSOLVE)
layout(set = 2, binding = 2) uniform texture2D flowTexture;
layout(set = 2, binding = 3) uniform texture2D dissolveTexture;
layout(set = 2, binding = 4) uniform sampler colorSampler;
layout(set = 2, binding = 5) uniform sampler fieldSampler;
#elif defined(YR_FLIPBOOK) || defined(YR_FLOW)
layout(set = 2, binding = 2) uniform texture2D flowTexture;
layout(set = 2, binding = 3) uniform sampler colorSampler;
layout(set = 2, binding = 4) uniform sampler fieldSampler;
#elif defined(YR_DISSOLVE)
layout(set = 2, binding = 2) uniform texture2D dissolveTexture;
layout(set = 2, binding = 3) uniform sampler colorSampler;
layout(set = 2, binding = 4) uniform sampler fieldSampler;
#else
layout(set = 2, binding = 2) uniform sampler colorSampler;
#endif

// 정점 셰이더 출력의 앞쪽부터 빠짐없이 받습니다.
layout(location = 0) in vec2 inUV;
layout(location = 1) in vec4 color;
layout(location = 2) in vec4 state;   // (더하기 정도, 녹는 정도, 다음 컷으로 가는 비율, 파티클마다의 무작위)
#if defined(YR_FLIPBOOK) || defined(YR_FLOW) || defined(YR_DISSOLVE)
layout(location = 3) flat in vec4 cell;
#endif
#if defined(YR_FLIPBOOK) || defined(YR_FLOW)
layout(location = 4) flat in vec4 next;   // FLIPBOOK: 다음 컷의 uv, FLOW: x 가 위상 [0, 1)
#endif
layout(location = 0) out vec4 outColor;

vec4 readColor(vec2 p) {
    vec4 t = texture(sampler2D(colorTexture, colorSampler), p);
    return vec4(material.params.x > 1.5 ? vec3(t.a) : t.rgb * mix(t.a, 1.0, material.params.x), t.a);
}

#if defined(YR_FLIPBOOK) || defined(YR_FLOW)
/// 민 uv 가 옆 컷을 읽지 않게(반 텍셀 안쪽).
vec4 readCell(vec2 p, vec4 c) {
    vec2 inset = 0.5 / vec2(textureSize(sampler2D(colorTexture, colorSampler), 0));
    return readColor(min(max(p, min(c.xy, c.zw) + inset), max(c.xy, c.zw) - inset));
}
vec2 direction(vec2 t) { return (t * 255.0 - 128.0) / 127.0; }
#endif

#if defined(YR_FLOW) || defined(YR_DISSOLVE)
vec2 shift(float random) { return vec2(random, fract(random * 157.6)); }
#endif

void main() {
    vec2 uv = inUV;
#if !defined(YR_FLIPBOOK) && !defined(YR_FLOW)
    // 띠: v 에 폭을 곱해 받아 폭으로 나눕니다 — 양 끝의 폭이 달라도 그림이 삼각형 경계에서 꺾이지 않습니다(state.z 가 폭).
    if (material.params.y > 0.5) { uv.y /= max(state.z, 1e-6); }
#endif
#if defined(YR_FLIPBOOK) || defined(YR_FLOW) || defined(YR_DISSOLVE)
    vec2 corner = (uv - cell.xy) / (cell.zw - cell.xy);
#endif
#if defined(YR_FLIPBOOK)
    // 움직임은 그림(텍스처) 공간: 이 컷의 텍셀이 다음 컷까지 가는 거리.
    vec2 uv1 = mix(next.xy, next.zw, corner);
    vec2 m0 = direction(texture(sampler2D(flowTexture, fieldSampler), uv).rg) * material.params.y * abs(cell.zw - cell.xy);
    vec2 m1 = direction(texture(sampler2D(flowTexture, fieldSampler), uv1).rg) * material.params.y * abs(next.zw - next.xy);
    vec4 t = mix(readCell(uv - m0 * state.z, cell), readCell(uv1 + m1 * (1.0 - state.z), next), state.z);
#elif defined(YR_FLOW)
    // 흐름은 사각형 공간(뒤집힌 컷도 같은 쪽으로 흐름). 위상이 0 으로 돌아가는 쪽의 몫이 0 이라 되감기는 티가 없습니다.
    vec2 v = direction(texture(sampler2D(flowTexture, fieldSampler), corner * material.params.z + shift(state.w) * material.params.w).rg);
    vec2 d = v * material.params.y * (cell.zw - cell.xy);
    float p0 = next.x, p1 = fract(next.x + 0.5);
    vec4 t = mix(readCell(uv - d * (p0 - 0.5), cell), readCell(uv - d * (p1 - 0.5), cell), abs(1.0 - 2.0 * p0));
#else
    vec4 t = readColor(uv);
#endif
    vec4 tint = material.color * color;
    vec3 rgb = t.rgb * tint.rgb;
#if defined(YR_DISSOLVE)
    // x: 0 이상이면 그대로, −테두리까지 테두리 색, 그 아래 부드러운 폭만큼 사라짐. 정도 0 이면 전부 그대로, 1 이면 전부 사라짐.
    float n = texture(sampler2D(dissolveTexture, fieldSampler), corner * material.dissolve.x + shift(state.w) * material.dissolve.w).r;
    float x = n - state.y * (1.0 + material.dissolve.y + material.dissolve.z);
    float keep = clamp((x + material.dissolve.z) / material.dissolve.y + 1.0, 0.0, 1.0);
    rgb = mix(rgb, material.edgeColor.rgb * t.a, clamp(-x / max(material.dissolve.z, 1e-4), 0.0, 1.0) * material.edgeColor.a);
    tint.a *= keep;
#endif
    outColor = vec4(rgb * tint.a, t.a * tint.a * (1.0 - state.x));
}
