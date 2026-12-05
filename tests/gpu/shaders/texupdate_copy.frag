#version 450
// texupdate 블록(spec-38 GB③): 순서 시험 텍스처(16×16)를 텍셀 1:1 로 타깃 텍스처에 옮깁니다(snapA·snapB — 그 노드가 본 내용을 남김).
layout(set = 0, binding = 0) uniform texture2D src;
layout(set = 0, binding = 1) uniform sampler samp;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = texelFetch(sampler2D(src, samp), ivec2(gl_FragCoord.xy), 0);
}
