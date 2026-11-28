// 빌트인 다각형 정점 셰이더(scene/yr_shape2d.h). CPU 가 삼각화한 정점·인덱스 메시입니다. 정점마다 가장자리 이음 벡터 dir(지역,
// 양옆 가장자리 바깥 법선과의 내적이 1)과 밀 거리(화면 논리 픽셀: 안쪽 정점 −0.5, 프린지 바깥 정점 +0.5)를 받습니다.
// 카메라 공간 점 = L·pos + L·dir / √|det L| × 밀 거리(L = 지역 → 카메라, 닮음 변환에서 정확·그 밖은 근사). 알파는 안쪽 1·바깥 0.
#include "view2d_layout.glsl"

layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inDir;
layout(location = 2) in float inOffset;
layout(location = 3) in vec4 inColor;

layout(location = 0) out vec4 outColor;
#ifdef YR_MASK
layout(location = 2) out vec2 outWorld;  // 월드 점(마스크)
#endif
#ifdef YR_GRADIENT
layout(location = 1) out vec2 outItem;   // 항목 지역 점(그라디언트)
#endif

void main() {
    mat3 toCam = view.view * instance.model;
    vec2 lx = (toCam * vec3(1.0, 0.0, 0.0)).xy;
    vec2 ly = (toCam * vec3(0.0, 1.0, 0.0)).xy;
    float s = inversesqrt(max(abs(lx.x * ly.y - ly.x * lx.y), 1e-12));
    vec2 cam = (toCam * vec3(inPosition, 1.0)).xy + (toCam * vec3(inDir, 0.0)).xy * (s * inOffset);
    vec3 clip = view.proj * vec3(cam, 1.0);
    outColor = vec4(inColor.rgb, inColor.a * (inOffset < 0.0 ? 1.0 : 0.0));
#ifdef YR_GRADIENT
    outItem = inPosition + inDir * (s * inOffset);
#endif
#ifdef YR_MASK
    outWorld = (instance.model * vec3(inPosition + inDir * (s * inOffset), 1.0)).xy;
#endif
    gl_Position = vec4(clip.xy, 0.0, 1.0);
}
