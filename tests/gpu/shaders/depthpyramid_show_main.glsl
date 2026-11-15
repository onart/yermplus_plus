// depthpyramid 블록(spec-09c RT4c)의 찍는 패스 몸통(depthpyramid_show.frag·depthpyramid_show_atlas.frag 가 꼴마다 넣음): 읽는 계약
// depth_pyramid.glsl 의 yrDepthPyramidLoad 로 수준마다 텍셀을 읽어, 수준 k 를 x = 수준 0 ~ k − 1 너비의 합부터 (0, 0) 행에 그 수준 크기로 늘어
// 놓습니다. 색 = (깊이, 1, 수준 / 16, 1), 수준 밖은 0. push.info: xy = 원본 크기, z = 수준 수.
#include "depth_pyramid.glsl"

layout(push_constant) uniform Push { ivec4 info; } pc;
layout(set = 0, binding = 0) uniform texture2D pyramid;
layout(set = 0, binding = 1) uniform sampler pointSampler;
layout(location = 0) out vec4 color;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    ivec2 s = pc.info.xy;
    int x0 = 0;
    color = vec4(0.0);
    for (int k = 0; k < pc.info.z; ++k) {
        if (p.x >= x0 && p.x < x0 + s.x) {
            if (p.y < s.y) {
                color = vec4(yrDepthPyramidLoad(pyramid, pointSampler, ivec2(p.x - x0, p.y), k, pc.info.xy), 1.0, float(k) / 16.0, 1.0);
            }
            break;
        }
        x0 += s.x;
        s = max(s >> 1, ivec2(1));
    }
}
