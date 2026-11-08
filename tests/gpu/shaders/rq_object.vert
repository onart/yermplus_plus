#version 450
// rayquery 블록(spec-09a RT2): 물체 하나. 위치는 vec4(메시마다 FLOAT·SNORM16 꼴이 달라도 같은 셰이더), 지역 → 월드는 push 의 3×4 행 우선.
layout(push_constant) uniform Push {
    mat4 viewProj;
    vec4 model[3];
    vec4 color;   // x = 물체 번호(인코딩)
} p;
layout(location = 0) in vec4 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 0) out vec3 vWorld;
layout(location = 1) out vec3 vNormal;
layout(location = 2) flat out vec4 vColor;
void main() {
    vec4 lp = vec4(aPos.xyz, 1.0);
    vec3 w = vec3(dot(p.model[0], lp), dot(p.model[1], lp), dot(p.model[2], lp));
    vWorld = w;
    vNormal = vec3(dot(p.model[0].xyz, aNormal), dot(p.model[1].xyz, aNormal), dot(p.model[2].xyz, aNormal));   // 축 배율만이라 방향이 맞음
    vColor = p.color;
    gl_Position = p.viewProj * vec4(w, 1.0);
}
