#version 450
#extension GL_EXT_samplerless_texture_functions : require
// depthload 거절 재료: 정수 텍스처를 가리킴.
layout(set = 0, binding = 0) uniform utexture2D ids;
#pragma yr_depth_load(0, 0)
layout(location = 0) out vec4 o;
void main() { o = vec4(float(texelFetch(ids, ivec2(gl_FragCoord.xy), 0).r)); }
