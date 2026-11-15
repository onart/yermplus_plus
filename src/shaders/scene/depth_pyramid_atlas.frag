#version 450
// 깊이 피라미드(DepthPyramid, yr_depth_pyramid.h, spec-09c RT4c) ATLAS 꼴의 모음: 수준 하나(수준 0 이면 원본 깊이, 아니면 그 수준 타깃)를
// 아틀라스의 그 수준 사각형(뷰포트·가위)에 텍셀 그대로 옮겨 그립니다. 정점은 tonemap.vert. push 는 정점 셰이더와 같은
// 블록(GLES 링크 조건 — depth_pyramid_reduce.frag 머리): params.xy = 0(뒤집기·회전 없음), zw = 사각형 원점(아틀라스 텍셀, float 으로 정확).
layout(push_constant) uniform Push {
    vec4 params;
} push;

layout(location = 0) in vec2 inUV;   // 정점 출력과 서명을 맞춤(쓰지 않음)
layout(set = 0, binding = 0) uniform texture2D sourceDepth;
#pragma yr_depth_load(0, 0)
layout(set = 0, binding = 1) uniform sampler pointSampler;
layout(location = 0) out vec4 outDepth;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy) - ivec2(push.params.zw);
    outDepth = vec4(texelFetch(sampler2D(sourceDepth, pointSampler), p, 0).r, 0.0, 0.0, 0.0);
}
