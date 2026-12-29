#version 450
// 보드의 사람 모델: 색 텍스처에 헤어의 머리 바탕(hair_head.frag)과 같은 빛.
layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUv;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform texture2D colorTexture;
layout(set = 0, binding = 1) uniform sampler colorSampler;
layout(push_constant) uniform Push {
    vec4 clip0, clip1, clip2, clip3;
    vec4 head0, head1, head2;
    vec4 light;
} pc;

void main() {
    // 색은 화면(sRGB) 값 그대로 다룸.
    vec3 c = texture(sampler2D(colorTexture, colorSampler), vUv).rgb;
    const float AMBIENT = 0.45;
    c *= AMBIENT + (1.0 - AMBIENT) * max(dot(normalize(vNormal), pc.light.xyz) * 0.75 + 0.25, 0.0);
    if (pc.light.w > 0.5) { c = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
    outColor = vec4(c, 1.0);
}
