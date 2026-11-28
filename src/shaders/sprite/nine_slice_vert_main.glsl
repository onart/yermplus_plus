// 빌트인 9-slice 정점 셰이더(scene/yr_nine_slice.h). 인스턴스 하나가 9-slice 하나이고 널 메시의 정점 54 가 조각 아홉의 삼각형 둘씩입니다.
// 정점 → (조각, 조각 안 귀퉁이) → 4×4 격자점 (gx, gy). 격자점의 자리·uv 는 격자 번호만으로 정해지므로(같은 식·같은 입력) 이웃 조각이
// 비트로 같은 변을 나눕니다. 지역 점 = position + R(angle) × (격자점 − pivot × size), R 은 (cos, sin).
// 여백: 한 축의 합이 size 보다 크면 그 축을 같은 비율로 줄임(합 0 이면 그대로).
#include "view2d_layout.glsl"

layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inSize;
layout(location = 2) in vec2 inPivot;
layout(location = 3) in vec2 inRotation;   // (cos, sin)
layout(location = 4) in vec4 inUV;         // 바깥 (u0, v0, u1, v1)
layout(location = 5) in vec4 inInnerUV;    // 안쪽 (u0, v0, u1, v1)
layout(location = 6) in vec4 inBorder;     // (왼, 위, 오른, 아래)
layout(location = 7) in vec4 inColor;

layout(location = 0) out vec2 outUV;
layout(location = 1) out vec4 outColor;
#ifdef YR_MASK
layout(location = 2) out vec2 outWorld;   // 월드 점(마스크)
#endif
#ifdef YR_LIT
#include "lit2d_vert.glsl"
layout(location = 2) out vec4 outFrame;   // 법선 텍스처 → 월드(lit2d.glsl)
#endif

void main() {
    int v = gl_VertexIndex;
    int piece = v / 6;
    int k = v - piece * 6;
    // 조각 안 삼각형 둘: (0,0) (1,0) (0,1) / (0,1) (1,0) (1,1)
    int cx = (k == 1 || k == 4 || k == 5) ? 1 : 0;
    int cy = (k == 2 || k == 3 || k == 5) ? 1 : 0;
    int row = piece / 3;
    int gx = piece - row * 3 + cx;
    int gy = row + cy;

    vec2 sum = inBorder.xy + inBorder.zw;
    vec2 fit = min(vec2(1.0), inSize / max(sum, vec2(1e-30)));
    vec2 lo = inBorder.xy * fit;
    vec2 hi = inBorder.zw * fit;
    float x = gx == 0 ? 0.0 : (gx == 1 ? lo.x : (gx == 2 ? inSize.x - hi.x : inSize.x));
    float y = gy == 0 ? 0.0 : (gy == 1 ? lo.y : (gy == 2 ? inSize.y - hi.y : inSize.y));
    float u = gx == 0 ? inUV.x : (gx == 1 ? inInnerUV.x : (gx == 2 ? inInnerUV.z : inUV.z));
    float w = gy == 0 ? inUV.y : (gy == 1 ? inInnerUV.y : (gy == 2 ? inInnerUV.w : inUV.w));

    vec2 d = vec2(x, y) - inPivot * inSize;
    vec2 local = inPosition + vec2(inRotation.x * d.x - inRotation.y * d.y, inRotation.y * d.x + inRotation.x * d.y);
    vec3 clip = view.viewProj * (instance.model * vec3(local, 1.0));
#ifdef YR_MASK
    outWorld = (instance.model * vec3(local, 1.0)).xy;
#endif
#ifdef YR_LIT
    mat2 m2 = mat2(instance.model[0].xy, instance.model[1].xy) * mat2(inRotation.x, inRotation.y, -inRotation.y, inRotation.x);
    outFrame = yrLit2DFrame(vec4(m2[0], m2[1]));
#endif
    outUV = vec2(u, w);
    outColor = inColor;
    gl_Position = vec4(clip.xy, 0.0, 1.0);
}
