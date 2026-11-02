// 톤 매핑 패스 조각 셰이더 몸통. tonemap.frag(sRGB 인코딩)·tonemap_srgb.frag(하드웨어 인코딩)가 YR_TONEMAP_ENCODE 를 정하고 넣습니다.
#include "tonemap.glsl"

layout(push_constant) uniform Push {
    vec4 params;
} push;
layout(set = 0, binding = 0) uniform texture2D source;
layout(set = 0, binding = 1) uniform sampler sourceSampler;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

void main() {
    vec3 c = yrToneMap(texture(sampler2D(source, sourceSampler), inUV).rgb, push.params.z, int(push.params.w + 0.5));
#ifdef YR_TONEMAP_ENCODE
    c = yrEncodeSrgb(c);
#endif
    outColor = vec4(c, 1.0);
}
