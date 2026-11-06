// 빌트인 unlit(yr_unlit.h)의 세트 선언. unlit.vert·unlit.frag 가 같이 씁니다.
// 세트 1·3 의 블록 꼴은 yr_scene.h 의 SceneViewData·SceneInstanceData 와 같습니다(std140). 세트 0 은 쓰지 않습니다.
// 세트 1 칸은 SceneViewData 뒤에 빛 블록(SceneLightBlock)이 이어지지만 unlit 은 빛을 쓰지 않아 앞부분만 선언합니다. 그림자 아틀라스
// (바인딩 1·2)는 쓰지 않아도 세트 레이아웃을 맞추려고 선언합니다(samplerShadow 라 WebGPU 종류도 맞음).
#include "yr_shader.glsl"

YR_DYNAMIC_UBO(1, 0, View) {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    vec4 cameraPosition;
    vec4 targetSize;
} view;
layout(set = 1, binding = 1) uniform texture2D shadowAtlas;
layout(set = 1, binding = 2) uniform samplerShadow shadowSampler;

layout(set = 2, binding = 0, std140) uniform Material {
    vec4 color;
} material;
layout(set = 2, binding = 1) uniform texture2D colorTexture;
layout(set = 2, binding = 2) uniform sampler colorSampler;

YR_DYNAMIC_UBO(3, 0, Instance) {
    mat4 model;
    mat3 normal;
    vec4 user;
} instance;
