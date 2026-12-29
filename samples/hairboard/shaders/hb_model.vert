#version 450
// 보드의 사람 모델(hb_model.h). 자리는 머리 좌표(한가운데가 원점). 목 위는 머리를 따라 움직이고 몸은 옮겨지기만 하며, 목에서 둘을 이어 섞습니다.
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vUv;

layout(push_constant) uniform Push {
    vec4 clip0, clip1, clip2, clip3;   // 세계 → 클립(행)
    vec4 head0, head1, head2;          // 머리 → 세계(행)
    vec4 light;                        // 빛 쪽 방향(세계), w = sRGB 로 쓰는 타깃이면 1, 카툰이면 + 2
} pc;

void main() {
    vec4 p = vec4(aPosition, 1.0);
    vec3 onHead = vec3(dot(pc.head0, p), dot(pc.head1, p), dot(pc.head2, p)), onBody = aPosition + vec3(pc.head0.w, pc.head1.w, pc.head2.w);
    vec3 turned = vec3(dot(pc.head0.xyz, aNormal), dot(pc.head1.xyz, aNormal), dot(pc.head2.xyz, aNormal));
    float follow = smoothstep(-1.35, -0.85, aPosition.y);
    vec4 world = vec4(mix(onBody, onHead, follow), 1.0);
    vNormal = mix(aNormal, turned, follow);
    vUv = aUv;
    gl_Position = vec4(dot(pc.clip0, world), dot(pc.clip1, world), dot(pc.clip2, world), dot(pc.clip3, world));
}
