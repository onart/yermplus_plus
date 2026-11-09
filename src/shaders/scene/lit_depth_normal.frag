#version 450
// 빌트인 lit 깊이·법선 선행(LitPipeline::depthNormalPrepass, spec-09b Q2): 색 타깃 0(RG16_FLOAT)에 월드 법선(정점 법선, 법선 맵 없음)을
// 팔면체 [-1, 1]² 로 씁니다(gbuffer.glsl 꼴, 아래 반구 접음 — ProbeNormalEncoding::OCTAHEDRAL). 정점은 lit.vert(깊이 선행과 같은 식).
// 입력은 lit.vert 출력 넷을 모두 선언하고 읽습니다(D3D12 는 조각 입력 서명이 정점 출력과 레지스터 순서까지 맞아야 PSO 가 만들어짐).
layout(location = 0) in vec3 inWorld;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inTangent;
layout(location = 0) out vec2 outNormal;

void main() {
    vec3 n = normalize(inNormal);
    vec2 p = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
    if (n.z < 0.0) { p = (1.0 - abs(p.yx)) * vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0); }
    // 나머지 입력을 지우지 못하게 읽음(닿지 않는 조건)
    if (inUV.x < -1e30) { p += inWorld.xy + inTangent.xy; }
    outNormal = p;
}
