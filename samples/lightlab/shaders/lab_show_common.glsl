// 실험장 중간 버퍼 보기의 공용(lab_show*.frag): push 꼴과 화면 → 원본 텍셀, sRGB 인코딩.
//   pc.mode.x = 보기 꼴, pc.mode.y = 채널·빛 번호, pc.mode.z = 수준, pc.mode.w = 1 이면 출력 sRGB 인코딩(UNORM 화면)
//   pc.size.xy = 원본 크기, pc.size.zw = 화면 크기(텍셀)   pc.param.x = 깊이 near, pc.param.y = 깊이 보기 거리
#ifndef LAB_SHOW_COMMON_GLSL_
#define LAB_SHOW_COMMON_GLSL_
layout(push_constant) uniform Push { ivec4 mode; ivec4 size; vec4 param; } pc;
layout(location = 0) out vec4 outColor;

ivec2 labSourceTexel() {
    vec2 uv = gl_FragCoord.xy / vec2(max(pc.size.zw, ivec2(1)));
    return clamp(ivec2(uv * vec2(pc.size.xy)), ivec2(0), max(pc.size.xy - 1, ivec2(0)));
}

vec3 labEncode(vec3 c) {
    if (pc.mode.w == 0) { return c; }
    c = clamp(c, 0.0, 1.0);
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}

// 역 Z 깊이(먼 면 0) → 보기 밝기(가까울수록 밝음, 보기 거리에서 0)
float labDepthShade(float d) {
    float z = d > 0.0 ? pc.param.x / d : 1e30;
    return clamp(1.0 - z / max(pc.param.y, 1e-3), 0.0, 1.0);
}
#endif
