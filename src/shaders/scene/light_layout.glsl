// 빌트인 lit(yr_lit.h)의 세트 선언. lit.vert·lit 조각 셰이더가 같이 씁니다.
// 세트 1 은 yr_scene.h 의 SceneViewData + SceneLightBlock, 세트 3 은 SceneInstanceData 와 같은 꼴입니다(std140). 세트 0 은 쓰지 않습니다.
// 세트 2 는 LitMaterial 의 값(정적 UBO)과 텍스처 넷(배열 하나, WebGPU 에서는 도구가 원소마다 바인딩으로 풂) + 샘플러 하나입니다.
#include "yr_shader.glsl"

#define YR_LIGHT_MAX 32
#define YR_LIGHT_DIRECTIONAL 0
#define YR_LIGHT_POINT 1
#define YR_LIGHT_SPOT 2

struct YrLight {
    vec4 positionRange;     // 월드 위치, 범위
    vec4 directionType;     // 빛이 나아가는 월드 방향(정규화), 종류
    vec4 colorIntensity;    // 선형 RGB, 세기
    vec4 spot;              // cos(안쪽 각), cos(바깥 각), 0, 0
};

YR_DYNAMIC_UBO(1, 0, View) {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    vec4 cameraPosition;
    vec4 targetSize;
    vec4 toneMap;           // 노출, 곡선, 0, 0
    vec4 ambientSky;
    vec4 ambientGround;
    uvec4 counts;           // 빛 수, 0, 0, 0
    YrLight lights[YR_LIGHT_MAX];
} view;

layout(set = 2, binding = 0, std140) uniform Material {
    vec4 baseColor;         // 선형 RGBA
    vec4 emissive;          // 선형 RGB, 0
    vec4 params;            // 금속도, 거칠기, 법선 배율, 0
} material;
// 0 기본색(sRGB 포맷이면 하드웨어가 선형으로), 1 법선(접선 공간, UNORM), 2 금속도·거칠기(G 거칠기, B 금속도 — glTF), 3 방출(sRGB)
layout(set = 2, binding = 1) uniform texture2D materialTextures[4];
layout(set = 2, binding = 2) uniform sampler materialSampler;

YR_DYNAMIC_UBO(3, 0, Instance) {
    mat4 model;
    mat3 normal;
    vec4 user;
} instance;
