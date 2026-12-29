#version 450
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform texture2D colorTexture;
layout(set = 0, binding = 1) uniform sampler colorSampler;
layout(push_constant) uniform Push {
    vec4 clip0, clip1, clip3;   // 세계 → 클립의 x·y·w(행)
    vec4 center;                // w = sRGB 로 쓰는 타깃이면 1
    vec4 right, up;             // 한가운데에서 가장자리까지(세계)
} pc;

void main() {
    vec4 c = texture(sampler2D(colorTexture, colorSampler), vUv);
    if (pc.center.w > 0.5) { c.rgb = mix(c.rgb / 12.92, pow((c.rgb + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c.rgb)); }
    outColor = c;
}
