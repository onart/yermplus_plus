#version 450
// 2D 이펙트 정점 셰이더(effect/yr_effect_draw2d.h). 인스턴스 하나가 파티클 하나이고 널 메시의 정점 넷이 귀퉁이입니다.
// 지역 점 = 가운데 + R(각) × ((귀퉁이 − 0.5) × 크기), R 은 (cos, sin) 으로 받습니다.
#include "../sprite/view2d_layout.glsl"

layout(location = 0) in vec2 inCenter;
layout(location = 1) in vec2 inSize;
layout(location = 2) in vec2 inRotation;   // (cos, sin)
layout(location = 3) in vec4 inUV;         // (u0, v0, u1, v1): 왼쪽 위, 오른쪽 아래
layout(location = 4) in vec4 inColor;      // 곱하지 않은 알파
layout(location = 5) in vec4 inState;      // (더하기 정도, 녹는 정도, 다음 컷으로 가는 비율, 파티클마다의 무작위)
layout(location = 6) in vec4 inNext;       // 다음 컷의 uv, 흐름 지도면 x 가 위상, 스크롤이면 무늬가 흐른 만큼

layout(location = 0) out vec2 outUV;
layout(location = 1) out vec4 outColor;
layout(location = 2) out vec4 outState;
layout(location = 3) flat out vec4 outCell;
layout(location = 4) flat out vec4 outNext;
layout(location = 5) out vec2 outPixels;    // 가운데에서 잰 자리(돌리기 전, px)

void main() {
    vec2 c = yrQuadCorner();
    vec2 d = (c - 0.5) * inSize;
    vec2 local = inCenter + vec2(inRotation.x * d.x - inRotation.y * d.y, inRotation.y * d.x + inRotation.x * d.y);
    vec3 clip = view.viewProj * (instance.model * vec3(local, 1.0));
    outUV = mix(inUV.xy, inUV.zw, c);
    outColor = inColor;
    outState = inState;
    outCell = inUV;
    outNext = inNext;
    outPixels = d;
    gl_Position = vec4(clip.xy, 0.0, 1.0);
}
