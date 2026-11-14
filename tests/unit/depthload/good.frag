#version 450
#extension GL_EXT_samplerless_texture_functions : require
// depthload 재료: 세트 0 에 float 텍스처(거름) + 깊이 읽기 자리 하나 + 깊이 읽기 배열(원소 둘), 세트 1 은 표시 없음.
layout(set = 0, binding = 0) uniform texture2D color;
layout(set = 0, binding = 1) uniform texture2D depth;
layout(set = 0, binding = 2) uniform texture2D depths[2];
layout(set = 0, binding = 3) uniform sampler linearSampler;
layout(set = 1, binding = 0) uniform texture2D other;
#pragma yr_depth_load(0, 1)
#pragma yr_depth_load(0, 2)
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    o = texture(sampler2D(color, linearSampler), uv) + texelFetch(depth, p, 0).rrrr + texelFetch(depths[0], p, 0).rrrr
        + texelFetch(depths[1], p, 0).rrrr + texelFetch(other, p, 0);
}
