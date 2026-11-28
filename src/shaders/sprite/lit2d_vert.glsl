// 2D 빌트인 LIT 판의 정점 쪽(lit2d.glsl 의 짝): 지역 → 월드 선형 부분 a(열 a.xy·a.zw)의 역전치를 조각으로 넘깁니다(부호는 det 를 따름 —
// 뒤집기 반영, 크기는 조각에서 버림).
#ifndef YR_LIT2D_VERT_GLSL_
#define YR_LIT2D_VERT_GLSL_
vec4 yrLit2DFrame(vec4 a) {
    float det = a.x * a.w - a.z * a.y;
    float s = det < 0.0 ? -1.0 : 1.0;
    return s * vec4(a.w, -a.z, -a.y, a.x);
}
#endif
