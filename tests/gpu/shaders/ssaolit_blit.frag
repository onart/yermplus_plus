#version 450
// ssaolit 블록의 옮기는 패스: 원본(타깃과 같은 크기)을 픽셀 그대로.
layout(set = 0, binding = 0) uniform texture2D source;
layout(set = 0, binding = 1) uniform sampler pointSampler;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = texelFetch(sampler2D(source, pointSampler), ivec2(gl_FragCoord.xy), 0);
}
