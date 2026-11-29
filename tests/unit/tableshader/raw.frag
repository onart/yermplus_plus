#version 450
#extension GL_EXT_nonuniform_qualifier : require
// 거절: 크기 없는 텍스처 배열을 매크로·표시 없이 손으로
layout(set = 0, binding = 0) uniform sampler samp;
layout(set = 1, binding = 0) uniform texture2D table[];
layout(location = 0) flat in uint slot;
layout(location = 0) out vec4 color;
void main() { color = texture(sampler2D(table[nonuniformEXT(slot)], samp), vec2(0.0)); }
