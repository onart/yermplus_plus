// 2D 그라디언트 띠(scene/yr_gradient2d.h, spec-31 OS3a). 도형 셋의 그라디언트 조각 셰이더(*_gradient.frag)가 씁니다.
// 머티리얼 블록은 color 뒤에 YR_GRADIENT_FIELDS 를 둡니다(detail::packGradient 의 칸 차례). Gradient2D::colorAt 과 같은 차례·식입니다.
// 종류·퍼짐·멈춤 수는 균일 값이라 갈래가 갈리지 않습니다.
#define YR_GRADIENT_FIELDS \
    vec4 gradParam;       /* 종류별 매개 */ \
    vec4 gradInfo;        /* (종류, 퍼짐, 멈춤 수, 0) */ \
    vec4 gradStops[2];    /* 위치 여덟 */ \
    vec4 gradInv[2];      /* 구간 역폭 일곱(같은 위치 = 1e30) */ \
    vec4 gradColors[8];   /* 미리 곱한 색 */

// 지역 점 p 의 띠 색(미리 곱한 알파).
#define YR_GRADIENT_COLOR(M, p, out_) { \
    vec2 gd_ = (p) - M.gradParam.xy; \
    float gt_; \
    if (M.gradInfo.x < 0.5) { gt_ = gd_.x * M.gradParam.z + gd_.y * M.gradParam.w; } \
    else if (M.gradInfo.x < 1.5) { vec2 gu_ = gd_ * M.gradParam.zw; gt_ = sqrt(dot(gu_, gu_)); } \
    else { gt_ = (atan(gd_.y, gd_.x) - M.gradParam.z) * 0.15915494; gt_ = gt_ - floor(gt_); } \
    if (M.gradInfo.y < 0.5) { gt_ = clamp(gt_, 0.0, 1.0); } \
    else if (M.gradInfo.y < 1.5) { gt_ = gt_ - floor(gt_); } \
    else { float gh_ = gt_ * 0.5; gh_ = gh_ - floor(gh_); gt_ = 1.0 - abs(gh_ * 2.0 - 1.0); } \
    vec4 gc_ = M.gradColors[0]; \
    int gn_ = int(M.gradInfo.z + 0.5); \
    for (int gi_ = 0; gi_ < 7; ++gi_) { \
        if (gi_ + 1 >= gn_) { break; } \
        float gf_ = clamp((gt_ - M.gradStops[gi_ >> 2][gi_ & 3]) * M.gradInv[gi_ >> 2][gi_ & 3], 0.0, 1.0); \
        gc_ = gc_ + (M.gradColors[gi_ + 1] - gc_) * gf_; \
    } \
    out_ = gc_; }
