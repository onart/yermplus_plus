// 2D 빌트인(yr_sprite.h)의 정점 셰이더 쪽 세트 선언. 세트 1·3 의 블록 꼴은 yr_scene.h 의 SceneViewData2D·SceneInstanceData2D 와
// 같습니다(std140, cmat3 = 열 셋이 vec4 간격). 세트 2(머티리얼)는 조각 셰이더만 선언합니다. 세트 0 은 쓰지 않습니다.
#include "yr_shader.glsl"

YR_DYNAMIC_UBO(1, 0, View2D) {
    mat3 view;
    mat3 proj;
    mat3 viewProj;
    vec4 cameraPosition;
    vec4 targetSize;
} view;

YR_DYNAMIC_UBO(3, 0, Instance2D) {
    mat3 model;
    vec4 user;
} instance;

// 널 메시의 정점 넷(TRIANGLE_STRIP): 0 (0,0) 왼쪽 위, 1 (1,0) 오른쪽 위, 2 (0,1) 왼쪽 아래, 3 (1,1) 오른쪽 아래.
vec2 yrQuadCorner() {
    return vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));
}
