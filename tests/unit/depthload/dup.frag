#version 450
#extension GL_EXT_samplerless_texture_functions : require
// depthload 거절 재료: 같은 자리를 두 번.
layout(set = 0, binding = 0) uniform texture2D depth;
#pragma yr_depth_load(0, 0)
#pragma yr_depth_load(0, 0)
layout(location = 0) out vec4 o;
void main() { o = texelFetch(depth, ivec2(gl_FragCoord.xy), 0); }
