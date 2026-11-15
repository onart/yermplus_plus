// SSAO(AmbientOcclusion, yr_ambient_occlusion.h, spec-09c RT4d) GTAO·업샘플 패스의 공용 조각. 세트 1 = 보기 UBO(동적, SceneViewData 까지만 — 빛 블록은
// 선언하지 않음, 칸 보폭은 보기 버퍼의 것). 정점은 tonemap.vert(push.params.x·y = 0)입니다.
//   좌표  FragCoord·texelFetch 의 행은 어느 백엔드든 텍스처 메모리 행(읽기 결과의 행)과 같습니다(클립 규약이 투영에서 맞춤). 그래서 대표
//         픽셀·잡음·표본 방향을 그 좌표로 두면 백엔드마다 같습니다(머리말 "길").
#ifndef YR_AO_LAYOUT_GLSL_
#define YR_AO_LAYOUT_GLSL_
#include "yr_shader.glsl"

YR_DYNAMIC_UBO(1, 0, View) {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    vec4 cameraPosition;
    vec4 targetSize;
    vec4 toneMap;
    mat4 invViewProj;
    mat4 prevViewProj;
    vec4 pixelToNdc;
    vec4 jitter;
} view;

#include "view_ray.glsl"

// 정수 해시(백엔드마다 같은 값).
uint yrAoHash(uvec2 t, uint frame) {
    uint v = t.x * 1973u + t.y * 9277u + frame * 26699u;
    v ^= v >> 16u;
    v *= 0x7feb352du;
    v ^= v >> 15u;
    v *= 0x846ca68bu;
    v ^= v >> 16u;
    return v;
}

#endif
