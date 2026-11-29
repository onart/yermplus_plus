#version 450
#pragma yr_texture_table
// tableshader 재료(spec-34 IBc·IBd): 바른 자원 표 셰이더 — SPIR-V·DXIL 만 구워져야 함
layout(set = 0, binding = 0) uniform sampler samp;
YR_TEXTURE_TABLE(1, 0, table);
layout(location = 0) flat in uint slot;
layout(location = 1) in vec2 uv;
layout(location = 0) out vec4 color;
void main() { color = texture(sampler2D(table[nonuniformEXT(slot)], samp), uv); }
