#version 450
#extension GL_EXT_samplerless_texture_functions : require
// subpass 블록, 보통 경로: 앞 패스의 HDR 텍스처를 같은 픽셀에서 읽어 톤 매핑합니다(사슬 경로와 같은 식).
#include "subpass_tone.glsl"

layout(set = 0, binding = 0) uniform texture2D hdr;
layout(location = 0) out vec4 ldr;

void main() {
    ldr = subpassTone(texelFetch(hdr, ivec2(gl_FragCoord.xy), 0));
}
