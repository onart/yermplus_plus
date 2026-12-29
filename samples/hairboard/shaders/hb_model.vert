#version 450
// 보드의 사람 모델(hb_model.h). 뼈대를 따라 옮겨진 정점(Skinning 의 출력, 모델 좌표)을 세계로.
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vUv;

layout(push_constant) uniform Push {
    vec4 clip0, clip1, clip2, clip3;   // 세계 → 클립(행)
    vec4 model0, model1, model2;       // 모델 → 세계(행, 크기는 고르게)
    vec4 light;                        // 빛 쪽 방향(세계), w = sRGB 로 쓰는 타깃이면 1, 카툰이면 + 2
} pc;

void main() {
    vec4 p = vec4(aPosition, 1.0), world = vec4(dot(pc.model0, p), dot(pc.model1, p), dot(pc.model2, p), 1.0);
    vNormal = vec3(dot(pc.model0.xyz, aNormal), dot(pc.model1.xyz, aNormal), dot(pc.model2.xyz, aNormal));
    vUv = aUv;
    gl_Position = vec4(dot(pc.clip0, world), dot(pc.clip1, world), dot(pc.clip2, world), dot(pc.clip3, world));
}
