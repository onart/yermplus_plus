// 빌트인 글자 정점 셰이더의 몸통(glyph.vert·glyph_snap.vert). 인스턴스 하나가 글리프 사각형 하나(yr_text_layout.h 의 GlyphQuad)입니다.
// YR_GLYPH_SNAP 이면 사각형의 왼쪽 위를 카메라 공간(1 단위 = 패스의 논리 픽셀)의 정수 격자로 옮기고 나머지 귀퉁이도 같은 만큼
// 옮깁니다(비트맵의 텍셀이 픽셀에 하나씩 맞게, 크기는 그대로). 반올림은 floor(x + 0.5) 입니다(GLSL round 의 0.5 는 구현마다 다름).
#include "view2d_layout.glsl"

layout(location = 0) in vec4 inRect;    // (x, y, 너비, 높이)
layout(location = 1) in vec4 inUV;      // (u0, v0, u1, v1)
layout(location = 2) in vec4 inColor;
layout(location = 3) in vec4 inFlags;   // x: 1 이면 돌린 글자(90° 시계 방향)

layout(location = 0) out vec2 outUV;
layout(location = 1) out vec4 outColor;
#ifdef YR_MASK
layout(location = 2) out vec2 outWorld;   // 월드 점(마스크 — 스냅 전 점, 스냅 이동은 1 픽셀 안)
#endif

void main() {
    vec2 c = yrQuadCorner();
    vec3 cam = view.view * (instance.model * vec3(inRect.xy + c * inRect.zw, 1.0));
#ifdef YR_GLYPH_SNAP
    vec3 origin = view.view * (instance.model * vec3(inRect.xy, 1.0));
    cam.xy += floor(origin.xy + 0.5) - origin.xy;
#endif
    vec3 clip = view.proj * cam;
#ifdef YR_MASK
    outWorld = (instance.model * vec3(inRect.xy + c * inRect.zw, 1.0)).xy;
#endif
    // 돌린 글자: 화면 왼쪽 위 = (u0, v1), 오른쪽 위 = (u0, v0), 오른쪽 아래 = (u1, v0), 왼쪽 아래 = (u1, v1).
    outUV = inFlags.x > 0.5 ? vec2(mix(inUV.x, inUV.z, c.y), mix(inUV.w, inUV.y, c.x)) : mix(inUV.xy, inUV.zw, c);
    outColor = inColor;
    gl_Position = vec4(clip.xy, 0.0, 1.0);
}
