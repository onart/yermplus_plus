#version 450
// 보드의 사람 모델: 색 텍스처에 헤어의 머리 바탕(hair_head.frag)과 같은 빛.
layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUv;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform texture2D colorTexture;
layout(set = 0, binding = 1) uniform sampler colorSampler;
layout(push_constant) uniform Push {
    vec4 clip0, clip1, clip2, clip3;
    vec4 model0, model1, model2;
    vec4 light;
} pc;

void main() {
    // 음영은 화면(sRGB) 값에 — 헤어의 색들과 같게.
    vec3 c = texture(sampler2D(colorTexture, colorSampler), vUv).rgb;
    c = mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
    const float AMBIENT = 0.45;
    float lit = dot(normalize(vNormal), pc.light.xyz);
    if (pc.light.w > 1.5) { c *= mix(vec3(0.84, 0.74, 0.78), vec3(1.0), smoothstep(-0.02, 0.02, lit + 0.10)); }
    else { c *= AMBIENT + (1.0 - AMBIENT) * max(lit * 0.75 + 0.25, 0.0); }
    if (mod(pc.light.w, 2.0) > 0.5) { c = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
    outColor = vec4(c, 1.0);
}
