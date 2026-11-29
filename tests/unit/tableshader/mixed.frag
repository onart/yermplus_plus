#version 450
#pragma yr_texture_table
// 거절: 자원 표는 세트를 통째로 차지(같은 세트에 샘플러)
layout(set = 1, binding = 0) uniform sampler samp;
YR_TEXTURE_TABLE(1, 1, table);
layout(location = 0) flat in uint slot;
layout(location = 0) out vec4 color;
void main() { color = texture(sampler2D(table[nonuniformEXT(slot)], samp), vec2(0.0)); }
