#version 450
// ktx2 블록: 2D 배열의 한 층(push 의 x).
layout(set = 0, binding = 0) uniform texture2DArray tex;
layout(set = 0, binding = 1) uniform sampler samp;
layout(push_constant) uniform Push {
    vec4 select;   // x = 층
} push;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(sampler2DArray(tex, samp), vec3(uv, push.select.x));
}
