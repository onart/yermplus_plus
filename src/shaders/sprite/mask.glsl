// 2D 알파 마스크(scene/yr_mask2d.h, spec-31 OS3c). *_mask 조각 셰이더가 씁니다. 머티리얼 블록 끝에 YR_MASK_FIELDS 를 둡니다
// (Mask2D 의 칸 차례). 월드 점 → 마스크 uv(2×3), uv 가 [0, 1] 밖이면 0, 채널 R 또는 A, 뒤집기면 1 − 값. 표본은 늘 읽습니다(갈래 밖).
#define YR_MASK_FIELDS \
    vec4 maskRow0;   /* u = dot(xy, w) + z */ \
    vec4 maskRow1;   /* v */ \
    vec4 maskInfo;   /* (채널 0 R·1 A, 뒤집기 0·1, 0, 0) */

#define YR_MASK_VALUE(M, T, S, W, out_) { \
    vec2 mu_ = vec2(dot(M.maskRow0.xy, W) + M.maskRow0.z, dot(M.maskRow1.xy, W) + M.maskRow1.z); \
    vec4 mt_ = texture(sampler2D(T, S), mu_); \
    float mv_ = M.maskInfo.x < 0.5 ? mt_.r : mt_.a; \
    mv_ = (mu_.x >= 0.0 && mu_.x <= 1.0 && mu_.y >= 0.0 && mu_.y <= 1.0) ? mv_ : 0.0; \
    out_ = M.maskInfo.y > 0.5 ? 1.0 - mv_ : mv_; }
