// 빌트인 스프라이트 정점 셰이더(yr_sprite.h). 인스턴스 하나가 스프라이트 하나이고 널 메시의 정점 넷이 귀퉁이입니다.
// 지역 점 = position + R(angle) × ((귀퉁이 − pivot) × size), R 은 (cos, sin) 으로 받습니다(y 가 아래라 양의 각은 화면에서 시계 방향).
#include "view2d_layout.glsl"

layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inSize;
layout(location = 2) in vec2 inPivot;
layout(location = 3) in vec2 inRotation;   // (cos, sin)
layout(location = 4) in vec4 inUV;         // (u0, v0, u1, v1): 왼쪽 위, 오른쪽 아래
layout(location = 5) in vec4 inColor;

layout(location = 0) out vec2 outUV;
layout(location = 1) out vec4 outColor;
#ifdef YR_MASK
layout(location = 2) out vec2 outWorld;   // 월드 점(마스크)
#endif

void main() {
    vec2 c = yrQuadCorner();
    vec2 d = (c - inPivot) * inSize;
    vec2 local = inPosition + vec2(inRotation.x * d.x - inRotation.y * d.y, inRotation.y * d.x + inRotation.x * d.y);
    vec3 clip = view.viewProj * (instance.model * vec3(local, 1.0));
#ifdef YR_MASK
    outWorld = (instance.model * vec3(local, 1.0)).xy;
#endif
    outUV = mix(inUV.xy, inUV.zw, c);
    outColor = inColor;
    gl_Position = vec4(clip.xy, 0.0, 1.0);
}
