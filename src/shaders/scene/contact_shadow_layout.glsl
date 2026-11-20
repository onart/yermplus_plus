// 접촉 그림자(ContactShadow, yr_contact_shadow.h, spec-09c RT4f) 패스의 선언. 세트 0 = 손잡이 UBO 0 · 깊이 1 · 법선 2 · 점 샘플러 3, 세트 1 = 보기
// UBO(동적, SceneViewData + SceneLightBlock 의 빛 배열까지 — 그림자 칸 배열은 선언하지 않음, 칸 보폭은 보기 버퍼의 것). 정점은 tonemap.vert
// (push.params 모두 0). 좌표는 ao_layout.glsl "좌표"와 같음(FragCoord 행 = 텍스처 메모리 행).
#ifndef YR_CONTACT_SHADOW_LAYOUT_GLSL_
#define YR_CONTACT_SHADOW_LAYOUT_GLSL_
#include "yr_shader.glsl"

#define YR_CONTACT_LIGHT_MAX 32       // light_layout.glsl YR_LIGHT_MAX
#define YR_CONTACT_LIGHT_DIRECTIONAL 0

// light_layout.glsl YrLight 와 같은 꼴.
struct YrContactLight {
    vec4 positionRange;     // 월드 위치, 범위
    vec4 directionType;     // 빛이 나아가는 월드 방향(정규화), 종류
    vec4 colorIntensity;
    vec4 spot;              // …, 칸 수 + 8 × (접촉 채널 + 1)
};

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
    vec4 ambientSky;
    vec4 ambientGround;
    uvec4 counts;           // 빛 수, 그림자 칸 수, 앞의 방향광 수, 0
    YrContactLight lights[YR_CONTACT_LIGHT_MAX];
} view;

layout(set = 0, binding = 0, std140) uniform ContactShadowParams {
    vec4 values;            // 길이, 두께, 법선 띄움, 0
    uvec4 flags;            // 걸음 수, 법선 부호화(1 = G 버퍼), 0, 0
} contactParams;

#include "view_ray.glsl"
#include "gbuffer.glsl"

#endif
