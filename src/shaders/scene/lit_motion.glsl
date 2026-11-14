// 모션 벡터(spec-09c RT4a, yr_lit.h 머리말 "모션 벡터"): 이번·지난 클립 위치(lit_motion.vert 의 location 4·5)에서 지터를 빼고
// 지난 픽셀 − 이번 픽셀(물리 픽셀, FragCoord 와 같은 좌표)을 냅니다. 정지 화면이면 지터가 있어도 0 입니다.
// 넣기 전에 세트 1 블록 view 를 pixelToNdc·jitter 까지 선언해 두어야 합니다(light_layout.glsl).
#ifndef YR_LIT_MOTION_GLSL_
#define YR_LIT_MOTION_GLSL_
vec2 yrMotionPixels(vec4 currentClip, vec4 previousClip) {
    vec2 k = view.pixelToNdc.xy;
    vec2 c = currentClip.xy / currentClip.w - view.jitter.xy * k;
    vec2 p = previousClip.xy / previousClip.w - view.jitter.zw * k;
    return (p - c) / k;
}
#endif
