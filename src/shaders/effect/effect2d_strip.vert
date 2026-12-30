#version 450
// 2D 이펙트 띠의 정점 셰이더(effect/yr_effect_strip2d.h). 인스턴스 하나가 구간 하나이고, 이웃한 구간은 나누는 변의 두 꼭짓점을 같은 값으로
// 받아 틈·겹침이 없습니다. 출력은 effect2d.vert 와 같은 자리(조각 셰이더를 나눠 씀): uv.y 는 폭을 곱한 것이고 상태의 셋째가 폭입니다.
#include "../sprite/view2d_layout.glsl"

layout(location = 0) in vec4 inStart;      // 시작 쪽 변의 (위 끝 xy, 아래 끝 xy). 위 = v 0
layout(location = 1) in vec4 inEnd;
layout(location = 2) in vec4 inUV;         // 컷 (u0, v0, u1, v1)
layout(location = 3) in vec4 inSpan;       // (시작·끝의 컷 안 자리 0~1, 시작·끝의 폭 px)
layout(location = 4) in vec4 inColor0;     // 곱하지 않은 알파
layout(location = 5) in vec4 inColor1;
layout(location = 6) in vec4 inState0;     // (더하기 정도, 녹는 정도, 0, 띠마다의 무작위)
layout(location = 7) in vec4 inState1;
layout(location = 8) in vec2 inPath;       // 시작·끝의 간 거리(px)
layout(location = 9) in vec4 inScroll;     // 무늬가 흐른 만큼

layout(location = 0) out vec2 outUV;
layout(location = 1) out vec4 outColor;
layout(location = 2) out vec4 outState;
layout(location = 3) flat out vec4 outCell;
layout(location = 4) flat out vec4 outNext;
layout(location = 5) out vec2 outPixels;   // (간 거리, 가운데 줄에서 잰 거리)

void main() {
    vec2 c = yrQuadCorner();   // x: 시작 → 끝, y: 위 → 아래
    bool last = c.x > 0.5, low = c.y > 0.5;
    vec4 side = last ? inEnd : inStart;
    vec2 local = low ? side.zw : side.xy;
    vec3 clip = view.viewProj * (instance.model * vec3(local, 1.0));
    float width = last ? inSpan.w : inSpan.z;
    vec4 state = last ? inState1 : inState0;
    outUV = vec2(mix(inUV.x, inUV.z, last ? inSpan.y : inSpan.x), (low ? inUV.w : inUV.y) * width);
    outColor = last ? inColor1 : inColor0;
    outState = vec4(state.xy, width, state.w);
    outCell = inUV;
    outNext = inScroll;
    outPixels = vec2(last ? inPath.y : inPath.x, (c.y - 0.5) * width);
    gl_Position = vec4(clip.xy, 0.0, 1.0);
}
