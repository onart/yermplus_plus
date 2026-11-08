#version 450
// subpass 블록, 사슬 경로: 서브패스 1 이 첨부 0(HDR)을 입력으로 읽어 첨부 1(LDR)에 톤 매핑합니다.
#include "subpass_tone.glsl"

YR_INPUT_ATTACHMENTS(0, 0x1)
layout(location = 1) out vec4 ldr;

void main() {
    ldr = subpassTone(YR_INPUT_ATTACHMENT_LOAD(0));
}
