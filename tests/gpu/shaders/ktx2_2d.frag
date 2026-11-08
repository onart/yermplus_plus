#version 450
// ktx2 블록: 2D 텍스처를 그대로(가장 가까운 텍셀·밉).
layout(set = 0, binding = 0) uniform texture2D tex;
layout(set = 0, binding = 1) uniform sampler samp;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(sampler2D(tex, samp), uv);
}
