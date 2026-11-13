#version 450
#extension GL_EXT_samplerless_texture_functions : require
// intformat 블록(spec-04r G10c)의 거절 검사용: float 샘플 자리(texture2D)에 정수 텍스처를 묶으면 MISMATCH·SAMPLE_TYPE 이어야 합니다.
layout(set = 0, binding = 0) uniform texture2D dataF;

layout(location = 0) in vec2 inPixel;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = texelFetch(dataF, ivec2(inPixel), 0);
}
