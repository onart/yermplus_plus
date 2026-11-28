// 2D 빌트인의 LIT 판(spec-32 HLa, scene/yr_light2d.h 머리말 "G 버퍼"). *_lit 조각 셰이더가 넣습니다: 색 출력 하나 대신 G 버퍼 칸 셋에 씁니다.
//   0 알베도(곧은 알파 색, a = 1), 1 법선·높이(x·y 월드 법선, z 높이, w 법선 텍스처 여부), 2 스페큘러(거칠기, 세기, 0, 0).
// 덮임(알파)이 0.5 보다 작은 픽셀은 버립니다(G 버퍼는 덮어쓰기라 반투명이 없음). 머티리얼 블록 끝에 YR_LIT2D_FIELDS 를 둡니다.
// 본문은 평소처럼 outColor 에 색을 셉니다(여기서는 출력이 아니라 전역 변수) — 끝에 yrLit2DWrite 를 부릅니다.
#ifndef YR_LIT2D_GLSL_
#define YR_LIT2D_GLSL_

#include "lit2d_fields.glsl"

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormalHeight;
layout(location = 2) out vec4 outSpecular;
vec4 outColor;

// color: 셈한 색(premultiplied 이면 미리 곱한 알파), n: 월드 법선(hasNormal 일 때만 봄), height: 월드 높이, spec: (거칠기, 세기).
void yrLit2DWrite(vec4 color, bool premultiplied, vec3 n, bool hasNormal, float height, vec2 spec) {
    if (color.a < 0.5) { discard; }
    vec3 rgb = premultiplied ? color.rgb / color.a : color.rgb;
    outAlbedo = vec4(rgb, 1.0);
    vec2 nxy = hasNormal ? normalize(n).xy : vec2(0.0);
    outNormalHeight = vec4(nxy, height, hasNormal ? 1.0 : 0.0);
    outSpecular = vec4(clamp(spec, 0.0, 1.0), 0.0, 0.0);
}

// 법선 텍스처 값(OpenGL 꼴: G = 위) → 월드 법선. frame = 지역(텍스처 y 아래) → 월드 2×2 의 역전치(열 우선 xy·zw, 크기 무관).
vec3 yrLit2DNormal(vec3 tex, vec4 frame) {
    vec3 t = tex * 2.0 - 1.0;
    vec2 local = vec2(t.x, -t.y);   // 텍스처 G = 위 → 지역 y 아래
    vec2 w = frame.xy * local.x + frame.zw * local.y;
    float lw = length(w);
    vec2 xy = lw > 1e-6 ? w / lw * length(local) : vec2(0.0);
    return normalize(vec3(xy, max(t.z, 0.0)));
}

#endif
