#version 450
// devicerecreate 블록(spec-62 3단계): 되살아나는 것을 모두 곱합니다(고정 유니폼 버퍼 + 텍스처 + 샘플러, 세트 1 은 갱신 가능 유니폼 버퍼).
layout(set = 0, binding = 0, std140) uniform Fixed { vec4 fixedColor; };
layout(set = 1, binding = 0, std140) uniform Updated { vec4 updatedColor; };
layout(set = 0, binding = 1) uniform texture2D tex;
layout(set = 0, binding = 2) uniform sampler samp;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(sampler2D(tex, samp), uv) * fixedColor * updatedColor;
}
