#version 450
#pragma yr_texture_table
#extension GL_EXT_samplerless_texture_functions : require
// 거절: 자원 표는 float texture2D 만(크기 없는 utexture2D)
YR_TEXTURE_TABLE(1, 0, table);
layout(set = 2, binding = 0) uniform utexture2D ints[];
layout(location = 0) flat in uint slot;
layout(location = 0) out vec4 color;
void main() { color = texelFetch(table[nonuniformEXT(slot)], ivec2(0), 0) + vec4(texelFetch(ints[nonuniformEXT(slot)], ivec2(0), 0)); }
