#version 450
// tableset 블록(spec-34 IBd): 세트 판(머티리얼 세트 길) — 세트 0 의 텍스처 하나를 샘플러로 읽습니다(칸마다 세트 하나·그리기 하나).
// 표 판(texturetable.frag)과 같은 입력을 받아 같은 그림을 내야 합니다.
layout(set = 0, binding = 0) uniform texture2D tex;
layout(set = 0, binding = 1) uniform sampler samp;

layout(location = 0) flat in uint inSlot;
layout(location = 1) in vec2 inUv;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(sampler2D(tex, samp), inUv);
}
