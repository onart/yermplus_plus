#version 450
layout(push_constant) uniform Push {
    vec4 rect;      // 왼쪽 위와 크기(아래로 -1 ~ 1)
    vec4 target;    // x = 아래쪽이 클립의 어느 부호인가, y = sRGB 로 쓰는 타깃이면 1
} pc;
layout(set = 0, binding = 0) uniform texture2D colorTexture;
layout(set = 0, binding = 1) uniform sampler pointSampler;
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

void main() {
    vec4 c = texture(sampler2D(colorTexture, pointSampler), vUv);
    if (c.a < 0.5) { discard; }
    if (pc.target.y > 0.5) { c.rgb = mix(c.rgb / 12.92, pow((c.rgb + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c.rgb)); }
    outColor = vec4(c.rgb, 1.0);
}
