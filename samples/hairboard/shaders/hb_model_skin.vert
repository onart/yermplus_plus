#version 450
// 보드의 사람 모델(hb_model.h), 컴퓨트 스키닝이 없는 백엔드의 것: 스킨 원본 정점을 여기서 뼈대에 맞춰 옮김(식은 skin.comp 와 같음). 나머지는 hb_model.vert.
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in uvec4 aJoints;
layout(location = 4) in vec4 aWeights;
layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vUv;

layout(set = 1, binding = 0, std140) uniform Palette { vec4 rows[64 * 3]; };   // HeadModel::MAX_JOINTS, 관절마다 3 x 4 행 우선

layout(push_constant) uniform Push {
    vec4 clip0, clip1, clip2, clip3;
    vec4 model0, model1, model2;
    vec4 light;
} pc;

void main() {
    float total = dot(aWeights, vec4(1.0));
    vec4 w = total > 0.0 ? aWeights / total : vec4(1.0, 0.0, 0.0, 0.0);
    vec4 m0 = vec4(0.0), m1 = vec4(0.0), m2 = vec4(0.0);
    for (int i = 0; i < 4; ++i) {
        int j = int(aJoints[i]) * 3;
        m0 += rows[j] * w[i];
        m1 += rows[j + 1] * w[i];
        m2 += rows[j + 2] * w[i];
    }
    vec4 at = vec4(aPosition, 1.0), p = vec4(dot(m0, at), dot(m1, at), dot(m2, at), 1.0);
    vec3 n = normalize(vec3(dot(m0.xyz, aNormal), dot(m1.xyz, aNormal), dot(m2.xyz, aNormal)));
    vec4 world = vec4(dot(pc.model0, p), dot(pc.model1, p), dot(pc.model2, p), 1.0);
    vNormal = vec3(dot(pc.model0.xyz, n), dot(pc.model1.xyz, n), dot(pc.model2.xyz, n));
    vUv = aUv;
    gl_Position = vec4(dot(pc.clip0, world), dot(pc.clip1, world), dot(pc.clip2, world), dot(pc.clip3, world));
}
