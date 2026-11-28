// 빌트인 SDF 도형 정점 셰이더(scene/yr_shape2d.h). 인스턴스 하나가 도형 하나이고 널 메시의 정점 넷이 귀퉁이입니다.
// 지역 점 = center + R(angle) × q, q = (2 × 귀퉁이 − 1) × (halfSize + 여유).
// 모양 틀 → 카메라 공간(1 단위 = 논리 픽셀) 의 선형 사상 L(열 = 모양 틀의 x·y 축이 화면에서 되는 벡터)을 셉니다.
//   여유: 축마다 논리 픽셀 하나(1 / |L 의 열|, AA 가 잘리지 않게).
//   L^-T: 조각 셰이더가 거리의 모양 틀 기울기를 화면 픽셀 기울기로 옮기는 데 씀(미분 없이 픽셀 폭을 정해 백엔드마다 같음).
#include "view2d_layout.glsl"

layout(location = 0) in vec2 inCenter;
layout(location = 1) in vec2 inHalfSize;
layout(location = 2) in vec2 inRotation;   // (cos, sin)
layout(location = 3) in vec3 inParams;     // (모서리 반지름, 테두리 두께, 종류)
layout(location = 4) in vec4 inFill;
layout(location = 5) in vec4 inStroke;

layout(location = 0) out vec2 outLocal;             // 모양 틀의 점(가운데 0)
layout(location = 1) flat out vec4 outShape;        // (반 너비, 반 높이 — 타원은 그 역수, 모서리 반지름, 테두리 두께)
layout(location = 2) flat out vec4 outFill;
layout(location = 3) flat out vec4 outStroke;
layout(location = 4) flat out vec4 outToPixel;      // L^-T 의 (00, 10, 01, 11): 픽셀 기울기 = (x·n.x + z·n.y, y·n.x + w·n.y)
layout(location = 5) flat out int outKind;
#ifdef YR_MASK
layout(location = 7) out vec2 outWorld;           // 월드 점(마스크)
#endif
#ifdef YR_GRADIENT
layout(location = 6) out vec2 outItem;           // 항목 지역 점(그라디언트)
#endif

void main() {
    vec2 c = yrQuadCorner();
    vec2 ax = inRotation;
    vec2 ay = vec2(-inRotation.y, inRotation.x);
    vec2 a = (view.view * (instance.model * vec3(ax, 0.0))).xy;
    vec2 b = (view.view * (instance.model * vec3(ay, 0.0))).xy;
    vec2 margin = vec2(inversesqrt(max(dot(a, a), 1e-12)), inversesqrt(max(dot(b, b), 1e-12)));
    float det = a.x * b.y - b.x * a.y;
    float inv = abs(det) > 1e-12 ? 1.0 / det : 0.0;
    vec2 q = (c * 2.0 - 1.0) * (inHalfSize + margin);
    vec2 local = inCenter + ax * q.x + ay * q.y;
    vec3 clip = view.viewProj * (instance.model * vec3(local, 1.0));
    outLocal = q;
#ifdef YR_MASK
    outWorld = (instance.model * vec3(local, 1.0)).xy;
#endif
#ifdef YR_GRADIENT
    outItem = local;
#endif
    int kind = int(inParams.z + 0.5);
    outKind = kind;
    // 타원은 조각 셰이더가 나누지 않게 반 크기의 역수를 넘김(정점 넷에서 한 번).
    outShape = vec4(kind == 1 ? 1.0 / max(inHalfSize, vec2(1e-6)) : inHalfSize, inParams.x, inParams.y);
    outFill = inFill;
    outStroke = inStroke;
    outToPixel = vec4(b.y, -b.x, -a.y, a.x) * inv;
    gl_Position = vec4(clip.xy, 0.0, 1.0);
}
