#version 450
// viewray 블록의 식 절반(spec-09a RT1 §3-7): 클립 규약 넷 × 화면 회전 넷(16 띠, 위 행부터)의 보기 값으로 공용 조각의 깊이 → 월드 → 깊이
// 왕복을 봅니다. 띠마다 보기 값(viewProj·invViewProj·pixelToNdc)은 블록이 엔진과 같은 식으로 만들어 세트 0 에 넣습니다. 픽셀마다
// 그 보기의 NDC 점 하나(xy ±0.98, 저장 깊이 0.002~1)를 골라 픽셀·저장 깊이로 바꾸고, yrDepthToWorld → yrWorldToDepth 와 viewProj 로
// 되돌린 NDC xy, yrPixelRay 방향을 견줍니다. 출력은 viewray_raster.frag 와 같은 꼴(R 깊이, G NDC xy, B 광선, A = 1).

struct YrSweepView {
    mat4 viewProj;
    mat4 invViewProj;
    vec4 pixelToNdc;
};
layout(set = 0, binding = 0, std140) uniform Sweep {
    YrSweepView views[16];
    vec4 size;              // 이 패스의 너비, 높이, 0, 0
} sweep;

YrSweepView view;           // view_ray.glsl 이 읽는 이름
#include "view_ray.glsl"

layout(location = 0) out vec4 outColor;

float hash(uvec2 p, uint k) {
    uint h = p.x * 73856093u ^ p.y * 19349663u ^ k * 83492791u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return float(h & 0xFFFFu) / 65535.0;
}

void main() {
    uvec2 p = uvec2(gl_FragCoord.xy);
    int band = min(int(gl_FragCoord.y * 16.0 / sweep.size.y), 15);
    view = sweep.views[band];
    vec2 ndc = vec2(hash(p, 1u), hash(p, 2u)) * 1.96 - 0.98;
    float depth = exp(mix(log(0.002), 0.0, hash(p, 3u)));
    vec4 k = view.pixelToNdc;
    vec2 pixel = vec2((ndc.x + 1.0) / k.x, (ndc.y + sign(k.y)) / k.y);
    vec3 world = yrDepthToWorld(pixel, depth);
    float d2 = yrWorldToDepth(world);
    float eDepth = abs(d2 - depth) / (1e-7 + 1e-4 * depth);
    vec4 c = view.viewProj * vec4(world, 1.0);
    float eXY = length(c.xy / c.w - ndc) / 1e-4;
    vec3 o, dir;
    yrPixelRay(pixel, o, dir);
    vec3 q = world - o;
    float eRay = length(q - dir * dot(q, dir)) / (1e-4 * length(q) + 1e-6);
    outColor = vec4(clamp(0.5 * eDepth, 0.0, 1.0), clamp(0.5 * eXY, 0.0, 1.0), clamp(0.5 * eRay, 0.0, 1.0), 1.0);
}
