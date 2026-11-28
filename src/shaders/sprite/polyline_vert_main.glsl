// 빌트인 폴리라인 정점 셰이더(scene/yr_shape2d.h). 인스턴스 하나가 구간 하나(점 넷: 앞 p0·시작 p1·끝 p2·뒤 p3)이고
// 널 메시의 정점 넷(TRIANGLE_STRIP)이 구간 사각형의 귀퉁이입니다(x: 0 시작·1 끝, y: 0 오른쪽(−법선)·1 왼쪽(+법선)).
// 모든 계산은 카메라 공간(1 단위 = 논리 픽셀)에서 합니다. 반 폭 h 는 픽셀 폭이면 그대로, 아니면 × √|det L|(L = 지역 → 카메라).
//
// 이음 쪽 귀퉁이: 이음점 b 의 이등분선(평균 접선 t 의 법선 방향) 위, 구간 가장자리 + 픽셀 하나(h + 1)에 닿는 거리 k = (h + 1) / cos(반각).
//   앞 구간의 끝 귀퉁이와 이 구간의 시작 귀퉁이는 같은 (앞, b, 뒤) 를 같은 길로 계산해 비트로 같습니다 — 정점이 어느 끝인지 먼저
//   고르고(atEnd) 점 셋을 골라 한 번만 계산함. 그래서 두 사각형이 이등분선 변을 정확히 나누고 겹치지 않습니다.
//   cos(반각) 은 1/16 아래로 내리지 않습니다(아주 급한 꺾임의 사각형이 끝없이 길어지지 않게 — 그때는 안쪽이 어긋날 수 있음).
// 끝(이음 없음) 쪽 귀퉁이: 끝점에서 밖으로 BUTT 는 1 픽셀, ROUND·SQUARE 는 h + 1, 옆으로 h + 1.
// 조각 셰이더에 주는 것(모두 flat): 시작점·접선, 길이·반 폭·양 끝의 종류, 양 끝 BEVEL 평면.
//   끝 종류: 0 BUTT, 1 ROUND(끝·이음 같음), 2 SQUARE, 3 MITER, 5 BEVEL(MITER 가 miterLimit 을 넘으면 BEVEL).
#include "view2d_layout.glsl"

layout(location = 0) in vec4 inA;        // (p0, p1)
layout(location = 1) in vec4 inB;        // (p2, p3)
layout(location = 2) in vec3 inParams;   // (반 폭, miterLimit, 표시: 이음 | 끝 << 2 | 앞 있음 << 4 | 뒤 있음 << 5 | 픽셀 폭 << 6)
layout(location = 3) in vec4 inColor;

layout(location = 0) out vec2 outPos;              // 카메라 공간 점
layout(location = 1) flat out vec4 outSeg;         // (시작점, 접선)
layout(location = 2) flat out vec4 outSeg2;        // (길이, 반 폭, 시작 종류, 끝 종류)
layout(location = 3) flat out vec4 outStartPlane;  // BEVEL 평면 (바깥 방향, 거리, 0)
layout(location = 4) flat out vec4 outEndPlane;
layout(location = 5) flat out vec4 outColor;
#ifdef YR_MASK
layout(location = 7) out vec2 outWorld;            // 월드 점(마스크, 카메라 공간 귀퉁이를 되돌림)
#endif
#ifdef YR_GRADIENT
layout(location = 6) out vec2 outItem;             // 항목 지역 점(그라디언트, 카메라 공간 귀퉁이를 되돌림)
#endif

void main() {
    vec2 c = yrQuadCorner();
    int flags = int(inParams.z + 0.5);
    int join = flags & 3;
    int cap = (flags >> 2) & 3;
    bool hasPrev = (flags & 16) != 0;
    bool hasNext = (flags & 32) != 0;
    bool pixelWidth = (flags & 64) != 0;

    mat3 toCam = view.view * instance.model;
    vec2 lx = (toCam * vec3(1.0, 0.0, 0.0)).xy;
    vec2 ly = (toCam * vec3(0.0, 1.0, 0.0)).xy;
    float h = pixelWidth ? inParams.x : inParams.x * sqrt(abs(lx.x * ly.y - ly.x * lx.y));
    float e = h + 1.0;

    vec2 p0 = (toCam * vec3(inA.xy, 1.0)).xy;
    vec2 p1 = (toCam * vec3(inA.zw, 1.0)).xy;
    vec2 p2 = (toCam * vec3(inB.xy, 1.0)).xy;
    vec2 p3 = (toCam * vec3(inB.zw, 1.0)).xy;
    vec2 seg = p2 - p1;
    float len = length(seg);
    vec2 u = seg / max(len, 1e-6);
    vec2 un = vec2(-u.y, u.x);

    // 양 끝의 종류와 BEVEL 평면(조각 셰이더용, flat 이라 모든 정점이 같은 값을 냄).
    vec4 planes[2];
    float kinds[2];
    for (int i = 0; i < 2; ++i) {
        bool has = i == 0 ? hasPrev : hasNext;
        vec2 a = i == 0 ? p0 : p1;
        vec2 b = i == 0 ? p1 : p2;
        vec2 d = i == 0 ? p2 : p3;
        vec2 t0 = normalize(b - a);
        vec2 t1 = normalize(d - b);
        vec2 ts = t0 + t1;
        float lts = length(ts);
        vec2 td = lts > 1e-4 ? ts / lts : t0;
        float ch = max(dot(td, t1), 0.0625);
        float turn = t0.x * t1.y - t0.y * t1.x;
        vec2 m = (turn >= 0.0 ? -1.0 : 1.0) * vec2(-td.y, td.x);
        float k = float(cap);
        if (has) {
            k = join == 1 ? 1.0 : (join == 2 || 1.0 / ch > inParams.y ? 5.0 : 3.0);
            if (lts <= 1e-4) { k = 1.0; }   // 되꺾임은 둥글게
        }
        kinds[i] = k;
        planes[i] = vec4(m, h * ch, 0.0);
    }

    // 이 정점의 귀퉁이(한 길로만 계산 — 머리말).
    bool atEnd = c.x > 0.5;
    float side = c.y * 2.0 - 1.0;
    vec2 corner;
    if (atEnd ? hasNext : hasPrev) {
        vec2 a = atEnd ? p1 : p0;
        vec2 b = atEnd ? p2 : p1;
        vec2 d = atEnd ? p3 : p2;
        vec2 t0 = normalize(b - a);
        vec2 t1 = normalize(d - b);
        vec2 ts = t0 + t1;
        float lts = length(ts);
        vec2 td = lts > 1e-4 ? ts / lts : t0;
        float ch = max(dot(td, t1), 0.0625);
        corner = b + vec2(-td.y, td.x) * (e / ch) * side;
    } else {
        float ext = cap == 0 ? 1.0 : e;
        corner = (atEnd ? p2 + u * ext : p1 - u * ext) + un * e * side;
    }

    outPos = corner;
    outSeg = vec4(p1, u);
    outSeg2 = vec4(len, h, kinds[0], kinds[1]);
    outStartPlane = planes[0];
    outEndPlane = planes[1];
    outColor = inColor;
#ifdef YR_MASK
    outWorld = (inverse(view.view) * vec3(corner, 1.0)).xy;
#endif
#ifdef YR_GRADIENT
    outItem = (inverse(toCam) * vec3(corner, 1.0)).xy;
#endif
    vec3 clip = view.proj * vec3(corner, 1.0);
    gl_Position = vec4(clip.xy, 0.0, 1.0);
}
