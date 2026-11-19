// SSR(ScreenSpaceReflection, yr_screen_reflection.h, spec-09c RT4e) 걷기·풀기 패스의 공용 조각. 세트 1 = 보기 UBO(동적, SceneViewData 까지만 —
// 빛 블록은 선언하지 않음, 칸 보폭은 보기 버퍼의 것). 정점은 tonemap.vert(push.params.y = 0). 좌표는 ao_layout.glsl "좌표"와 같음(FragCoord 행 =
// 텍스처 메모리 행).
#ifndef YR_SSR_LAYOUT_GLSL_
#define YR_SSR_LAYOUT_GLSL_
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
#include "gbuffer.glsl"

// 표면 텍셀 → (법선 xyz, 거칠기). SURFACE_PREPASS = (팔면체 [-1, 1]² xy, 거칠기, 금속도), GBUFFER = (법선 12 + 12 비트, 거칠기).
vec4 yrSsrSurface(vec4 e, bool gbuffer) {
    if (gbuffer) { return vec4(yrGBufferDecodeNormal(e.rgb), e.a); }
    vec3 n = vec3(e.xy, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0) { n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0); }
    return vec4(normalize(n), e.z);
}

// 클립 좌표 → (픽셀 xy, 저장 깊이). yrDepthToWorld 의 거꾸로(view_ray.glsl "규약"). w ≤ 0 이면 정해지지 않음.
vec3 yrSsrClipToScreen(vec4 c) {
    vec4 k = view.pixelToNdc;
    vec3 ndc = c.xyz / c.w;
    return vec3((ndc.x + 1.0) / k.x, (ndc.y + sign(k.y)) / k.y, (ndc.z - (1.0 - k.z)) / k.z);
}

#endif
