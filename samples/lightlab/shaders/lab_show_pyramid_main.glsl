// 실험장 깊이 피라미드 보기 몸통(lab_show_pyramid.frag·lab_show_pyramid_atlas.frag 가 꼴마다 넣음): 수준 pc.mode.z 를 화면 전체로 늘려
// 깊이 밝기로 보입니다. pc.size.xy = 수준 0 크기, pc.param.zw = 그 수준 크기.
#include "depth_pyramid.glsl"
#include "lab_show_common.glsl"
layout(set = 0, binding = 0) uniform texture2D pyramid;
layout(set = 0, binding = 1) uniform sampler pointSampler;

void main() {
    ivec2 levelSize = max(ivec2(pc.param.zw), ivec2(1));
    vec2 uv = gl_FragCoord.xy / vec2(max(pc.size.zw, ivec2(1)));
    ivec2 texel = clamp(ivec2(uv * vec2(levelSize)), ivec2(0), levelSize - 1);
    float d = yrDepthPyramidLoad(pyramid, pointSampler, texel, pc.mode.z, pc.size.xy);
    outColor = vec4(vec3(labDepthShade(d)), 1.0);
}
