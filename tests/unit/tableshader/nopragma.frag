#version 450
// 거절: #pragma yr_texture_table 없이 YR_TEXTURE_TABLE
layout(set = 0, binding = 0) uniform sampler samp;
YR_TEXTURE_TABLE(1, 0, table);
layout(location = 0) out vec4 color;
void main() { color = texture(sampler2D(table[0], samp), vec2(0.0)); }
